#include "../probe.h"
#include <functional>
#include "../omnuvsession.h"
#include "../linkcli.h"
#include "../settingsmove.h"
#include "../logdirectory.h"
#include "../firstrun.h"
#include "../deeplink.h"
#include "../pairing.h"
#include "../signin.h"
#include "../../backend/nvpairingmanager.h"
#include "../../backend/nvcomputer.h"
#include "../../backend/identitymanager.h"
#include <QElapsedTimer>
#include <unistd.h>
#include <sys/un.h>
#include <sys/socket.h>
#include <thread>
#include <atomic>
#include <QLocalSocket>
#include <QHostAddress>
#include <cmath>
#include <QNetworkReply>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QSslServer>
#include <QProcess>
#include <QScopeGuard>
#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QSignalSpy>
#include <QDesktopServices>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>
#include <QFile>
#include <QDir>
#include <QQuickView>
#include <QQuickItem>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlComponent>

QAtomicInt g_AsyncLoggingEnabled;

// Requests can finish in any order. Tests exercise the real QNAM callbacks.
class HeldServer : public QTcpServer {
public:
    struct Call { QByteArray path, body; QPointer<QTcpSocket> socket; QByteArray method; QByteArray head; };
    QList<Call> calls;
    HeldServer() {
        listen(QHostAddress::LocalHost);
        connect(this,&QTcpServer::newConnection,this,[this]() {
            while (hasPendingConnections()) {
                auto socket=nextPendingConnection();
                auto buffer=std::make_shared<QByteArray>();
                auto captured=std::make_shared<bool>(false);
                connect(socket,&QTcpSocket::readyRead,this,[this,socket,buffer,captured]() {
                    *buffer += socket->readAll();
                    if (*captured) return;
                    int split=buffer->indexOf("\r\n\r\n");
                    if (split<0) return;
                    int length=0;
                    for (auto line:buffer->left(split).split('\n'))
                        if (line.toLower().startsWith("content-length:")) length=line.mid(15).trimmed().toInt();
                    if (buffer->size()<split+4+length) return;
                    *captured=true;
                    calls.append({buffer->split(' ').at(1),buffer->mid(split+4,length),socket,buffer->split(' ').at(0),buffer->left(split)});
                });
            }
        });
    }
    QByteArray url() const { return "http://127.0.0.1:"+QByteArray::number(serverPort()); }
    int find(const QByteArray& path, int after=0) const {
        for (int i=after;i<calls.size();++i) if (calls[i].path==path) return i;
        return -1;
    }
    // One request header's value, as sent, or "" when it was not.
    QByteArray header(int i, const QByteArray& name) const {
        for (auto line:calls[i].head.split('\n')) {
            line=line.trimmed();
            if (line.toLower().startsWith(name.toLower()+":")) return line.mid(name.size()+1).trimmed();
        }
        return QByteArray();
    }
    int count(const QByteArray& path) const {
        int n=0; for (const auto& call:calls) if(call.path==path) ++n; return n;
    }
    void answer(int i,int status,const QByteArray& body) {
        auto socket=calls[i].socket;
        if (!socket || socket->state()!=QAbstractSocket::ConnectedState) return;
        socket->write("HTTP/1.1 "+QByteArray::number(status)+" Result\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+"\r\n\r\n"+body);
        socket->disconnectFromHost();
    }
};

// Catches what the window hands the system browser, so a test can say which
// page was opened, and how many times, without a browser.
class OpenedPages : public QObject {
    Q_OBJECT
public:
    QList<QUrl> pages;
public slots:
    void open(const QUrl& url) { pages.append(url); }
};

// Intercepts HTTPS in memory: no request can leave the test process.
class ControlledReply : public QNetworkReply {
    QByteArray bytes; qint64 offset=0;
public:
    bool aborted=false;
    ControlledReply(const QNetworkRequest& request,QNetworkAccessManager::Operation op,QObject* parent):QNetworkReply(parent) {
        setRequest(request); setUrl(request.url()); setOperation(op); open(QIODevice::ReadOnly);
    }
    void abort() override { aborted=true; setError(OperationCanceledError,"cancelled"); setFinished(true); emit finished(); }
    void complete(int status,const QByteArray& body) { bytes=body; setAttribute(QNetworkRequest::HttpStatusCodeAttribute,status); setFinished(true); emit readyRead(); emit finished(); }
    qint64 bytesAvailable() const override { return bytes.size()-offset+QNetworkReply::bytesAvailable(); }
    qint64 readData(char* data,qint64 max) override {
        auto n=qMin(max,qint64(bytes.size())-offset); if(n<=0) return -1;
        memcpy(data,bytes.constData()+offset,n); offset+=n; return n;
    }
};
class ControlledNetwork : public QNetworkAccessManager {
public:
    QList<QPointer<ControlledReply>> calls;
protected:
    QNetworkReply* createRequest(Operation op,const QNetworkRequest& request,QIODevice*) override {
        auto reply=new ControlledReply(request,op,this); calls.append(reply); return reply;
    }
};

// Public IPC protocol exercised without reaching the machine's installed daemon.
class FixtureTunnel {
public:
    QJsonObject membership;
    bool hasIdentity = false, verified = false;
    int state = 0;
    QString revision = "empty";
    QStringList commands;
    QString answer(const QString& line) {
        commands << line.section(' ', 0, 0); // never retain setup key payloads
        // Qualified by deployment since 22 September (`membership-v1 <core>`); the
        // bare form is what an older client asks. Answering only the bare form
        // made every enrollment test here fail with "update the network service".
        if (line == "membership-v1" || line.startsWith("membership-v1 ")) return QString::fromUtf8(QJsonDocument(QJsonObject{
            {"version",1},{"state",state},{"error",""},{"address","10.210.0.10"},{"has_identity",hasIdentity},{"verified",verified},{"pending",false},
            {"revision",revision},{"membership",membership.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(membership)}}).toJson(QJsonDocument::Compact));
        if (line == "state") return QString("state %1 10.210.0.10 fixture.internal").arg(state);
        if (line.startsWith("enrol-v1 ")) {
            const auto body = QJsonDocument::fromJson(QByteArray::fromBase64(line.section(' ',1).toLatin1())).object();
            if (body.value("expected_revision").toString() != revision) return "err membership changed";
            membership = body.value("membership").toObject(); hasIdentity = verified = true;
            revision = "joined"; state = 2; return "ok";
        }
        if (line.startsWith("resume-v1 ")) {
            const auto wanted = QJsonDocument::fromJson(QByteArray::fromBase64(line.section(' ',1).toLatin1())).object();
            if (!verified || wanted != membership) return "err membership mismatch";
            state = 2; return "ok";
        }
        if (line.startsWith("stop-v1 ")) { state = 0; return "ok"; }
        return "err unsupported";
    }
};

class OmnuvSessionTest : public QObject {
    Q_OBJECT
    static QJsonObject machine(const char* id,const char* host) {
        return {{"id",id},{"name",id},{"private_name",host},{"status","Running"},{"stream_app","Desktop"}};
    }
    void prepare(OmnuvSession& s) {
        s.m_refreshTimer.stop(); s.m_windowVisible=false;
        s.m_identityKnown=true; s.m_projectId="a"; s.m_accountId="account-a";
        s.m_tunnel->m_request=[](const QString& line) { FixtureTunnel daemon; return daemon.answer(line); };
        s.m_projectIds={"a","b"}; s.m_projectNames={"A","B"};
        s.updateNetworkScope();
    }
    // H12: one sign-in at `typed`, whose /v1/me names `own` as the Core's own
    // address; `own` answers `code` for account `there`. Says where it ended.
    void canonicalAttempt(int code, const char* there, QString* ended, QString* ownUrl) {
        HeldServer typed, own; qputenv("OMNUV_FIXTURE_URL",typed.url()); OmnuvSession s; prepare(s);
        *ownUrl=QString::fromUtf8(own.url());
        // The constructor asked too; the request made here supersedes it, so
        // both are waited for and the later one is answered.
        s.m_identityPending=false; s.fetchIdentity();
        QTRY_VERIFY(typed.count("/v1/me")>=2);
        const auto latest=typed.find("/v1/me",typed.find("/v1/me")+1);
        auto me=QJsonDocument::fromJson(identity()).object(); me["core"]=*ownUrl;
        typed.answer(latest,200,QJsonDocument(me).toJson());
        QTRY_VERIFY(own.find("/v1/me")>=0);
        auto answer=QJsonDocument::fromJson(identity()).object(); answer["user_id"]=QString::fromLatin1(there);
        own.answer(own.find("/v1/me"),code,code==200 ? QJsonDocument(answer).toJson() : QByteArray(R"({"error":"unauthorized"})"));
        QTest::qWait(100);
        *ended=s.coreUrl();
    }
private slots:
    void coreTlsOffersTheHybridThenStandaloneKemsBeforeClassicalGroups() {
        if (QSslSocket::activeBackend() != "openssl" || QSslSocket::sslLibraryVersionNumber() < 0x30500000L)
            QSKIP("Requires the OpenSSL 3.5 backend");
        HeldServer server;
        qputenv("OMNUV_FIXTURE_URL", server.url());
        OmnuvSession s;
        const auto request = s.requestAt("https://core.invalid", "/health", false);
        const auto tls = request.sslConfiguration();
        const auto options = tls.backendConfiguration();
        const auto groups = options.value("Groups").toByteArray();
        QVERIFY(groups.startsWith("*X25519MLKEM768:MLKEM1024:MLKEM768:*X25519:"));
        QCOMPARE(groups.count("MLKEM"), 3);
        QCOMPARE(groups.count("*"), 2);
        QVERIFY(options.value("SignatureAlgorithms").toByteArray().startsWith("mldsa65:"));
        QCOMPARE(options.value("Ciphersuites").toByteArray(),
                 QByteArray("TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256"));
        QVERIFY(tls.peerVerifyMode() != QSslSocket::VerifyNone);
    }
    void installedLogsUseTheUserDataDirectory() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto old = qgetenv("XDG_DATA_HOME");
        qputenv("XDG_DATA_HOME", root.path().toUtf8());
        const auto location = omnuvInstalledLogDir();
        if (old.isNull()) qunsetenv("XDG_DATA_HOME"); else qputenv("XDG_DATA_HOME", old);
        QCOMPARE(location, root.filePath("Omnuv"));
        QVERIFY(QFileInfo(location).isDir());
    }

    void materialLabelsAndWindowUseTheSamePaletteInBothThemes() {
        QFile source("/src/app/gui/main.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(source.readAll());
        QString bindings;
        for (const auto& line:text.split('\n')) {
            if (line.trimmed().startsWith("Material.theme:") || line.trimmed().startsWith("Material.background:")) bindings+=line+"\n";
        }
        QVERIFY(bindings.contains("Material.theme:")); QVERIFY(bindings.contains("Material.background:"));
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQmlEngine engine; QQmlComponent component(&engine);
        component.setData(("import QtQuick\nimport QtQuick.Controls.Material\nApplicationWindow { width: 700; height: 220; visible: true; property bool dark: false; palette.window: dark ? '#303030' : '#fafafa'; property alias labelColor: label.color;\n"
            +bindings+"Label { id: label; anchors.centerIn: parent; text: 'Project research — GPU workstation'; font.pixelSize: 24 }\n}").toUtf8(),QUrl("qrc:/omnuv/MaterialPaletteTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000); QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        auto object=component.create(); QVERIFY2(object,qPrintable(component.errorString()));
        std::unique_ptr<QObject> owned(object); auto window=qobject_cast<QQuickWindow*>(object); QVERIFY(window);
        const auto luminance=[](QColor color) {
            const auto channel=[](double value) { return value<=0.04045 ? value/12.92 : std::pow((value+0.055)/1.055,2.4); };
            return .2126*channel(color.redF())+.7152*channel(color.greenF())+.0722*channel(color.blueF());
        };
        for (const bool dark : {false,true,false}) {
            object->setProperty("dark",dark); QTest::qWait(100);
            const auto foreground=object->property("labelColor").value<QColor>();
            const auto background=window->color();
            const double fg=luminance(foreground), bg=luminance(background);
            QVERIFY2((qMax(fg,bg)+.05)/(qMin(fg,bg)+.05)>=4.5,"Material body text must contrast with the actual window background");
            QCOMPARE(background,QColor(dark ? "#303030" : "#fafafa"));
            QVERIFY(dark ? foreground.lightnessF()>.5 : foreground.lightnessF()<.5);
            auto shot=window->grabWindow(); QVERIFY(!shot.isNull());
            QVERIFY(shot.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+(dark ? "/material-dark.png" : "/material-light.png")));
        }
    }
    void persistenceNoticeRendersAndTracksTheSessionWarning() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.m_storeToken=[](const QString&) { return false; }; s.saveToken("fixture-only");
        QFile source("/src/app/omnuv/OmnuvView.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        auto text=QString::fromUtf8(source.readAll());
        const auto begin=text.indexOf("    component Notice: Rectangle {");
        const auto end=text.indexOf("    // Nothing to show yet",begin);
        QVERIFY(begin>=0 && end>begin);
        const auto bindingBegin=text.lastIndexOf("        Notice {",text.indexOf("objectName: \"credentialWarning\""));
        const auto bindingEnd=text.indexOf("        }",bindingBegin)+9;
        QVERIFY(bindingBegin>=0 && bindingEnd>bindingBegin);
        auto binding=text.mid(bindingBegin,bindingEnd-bindingBegin).replace("Omnuv.","sample.");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        QQuickView view;
        view.engine()->rootContext()->setContextProperty("sample",&s);
        QQmlComponent component(view.engine());
        component.setData(("import QtQuick\nimport QtQuick.Controls\nimport QtQuick.Layouts\nimport Omnuv 1.0\nRectangle { width: 900; height: 160; color: \"white\"\n"
            +text.mid(begin,end-begin)+"\nColumnLayout { anchors.fill: parent; anchors.margins: 16;\n"+binding+"\n}\n}").toUtf8(),QUrl("qrc:/omnuv/NoticeTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000);
        QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        auto object=component.create(); QVERIFY2(object,qPrintable(component.errorString()));
        view.setContent(QUrl("qrc:/omnuv/NoticeTest.qml"),&component,object); view.show();
        auto notice=object->findChild<QQuickItem*>("credentialWarning"); QVERIFY(notice);
        QTRY_VERIFY(notice->isVisible()); QCOMPARE(notice->property("text").toString(),s.credentialWarning());
        QTest::qWait(150); auto screenshot=view.grabWindow(); QVERIFY(!screenshot.isNull());
        const auto output=qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+"/credential-warning.png";
        QVERIFY(screenshot.save(output));
        s.setStatus(QString()); QVERIFY(notice->isVisible());
        s.m_storeToken=[](const QString&) { return true; }; s.saveToken("fixture-only");
        QTRY_VERIFY(!notice->isVisible());
    }
    static QByteArray identity(const QJsonArray& projects = QJsonArray{QJsonObject{{"id","a"},{"name","A"}}}) {
        return QJsonDocument(QJsonObject{{"user_id","account-a"},{"email","buyer@example.test"},{"organization_name","Fixture"},
            {"organization_role","owner"},{"projects",projects}}).toJson();
    }
    void gameStreamQueriesStayOutOfLogsAndErrors() {
        HeldServer server;
        NvHTTP http(NvAddress("127.0.0.1", server.serverPort()), server.serverPort(), {}, false);
        QTimer timer;
        connect(&timer,&QTimer::timeout,&server,[&]() {
            if (!server.calls.isEmpty()) { timer.stop(); server.answer(0,404,""); }
        });
        timer.start(5);
        static std::atomic_bool leaked;
        leaked = false;
        const auto previous = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& text) {
            if (text.contains("fixture-secret")) leaked = true;
        });
        QString error;
        try {
            http.openConnectionToString(QUrl(QString::fromUtf8(server.url())), "pair",
                                        "clientpairingsecret=fixture-secret", 2000);
        } catch (const QtNetworkReplyException& e) { error = e.toQString(); }
        qInstallMessageHandler(previous);
        QVERIFY(!server.calls.isEmpty() && server.calls[0].path.contains("fixture-secret"));
        QVERIFY(!leaked.load());
        QVERIFY(!error.isEmpty() && !error.contains("fixture-secret"));
    }
    void aPairingHashWithoutTheChallengeCannotAdvance() {
        HeldServer server;
        NvComputer computer{};
        computer.activeAddress=NvAddress("127.0.0.1",server.serverPort());
        computer.activeHttpsPort=server.serverPort(); computer.isNvidiaServerSoftware=false;
        NvPairingManager pairing(&computer); QSslCertificate cert;
        QTimer timer; int answered=0;
        connect(&timer,&QTimer::timeout,&server,[&]() {
            if (answered >= server.calls.size()) return;
            QByteArray xml = "<root status_code=\"200\"><paired>1</paired>";
            if (answered == 0) xml += "<plaincert>" + IdentityManager::get()->getCertificate().toHex() + "</plaincert>";
            if (answered == 1) xml += "<challengeresponse>" + QByteArray(64,'0') + "</challengeresponse>";
            server.answer(answered++,200,xml+"</root>");
        });
        timer.start(5);
        QCOMPARE(pairing.pair("7.0.0.0","1234",cert,2000),NvPairingManager::FAILED);
        QCOMPARE(server.calls.size(),3);
        QVERIFY(server.calls.last().path.startsWith("/unpair?"));
        QVERIFY(cert.isNull());
    }
    void automaticPinRequiresCoresMatchingAddress() {
        ControlledNetwork net; OmnuvPairing pairing(&net);
        QSignalSpy failed(&pairing,&OmnuvPairing::failed);
        for (const auto& address : {"", "10.208.0.8"}) {
            pairing.deliver("10.208.0.9","1234","test","","test","fixture-only",address);
            QTRY_VERIFY(!failed.isEmpty() || !net.calls.isEmpty());
            QVERIFY(net.calls.isEmpty()); failed.clear();
        }
    }
    void lateHealthRepliesCannotReplaceTheLatestReading() {
        HeldServer oldCore, newCore; OmnuvProbe probe;
        probe.setCoreUrl(QString::fromUtf8(oldCore.url())); probe.check();
        QTRY_COMPARE(oldCore.count("/health"),1);
        probe.setCoreUrl(QString::fromUtf8(newCore.url())); probe.check();
        QTRY_COMPARE(newCore.count("/health"),1);
        probe.check(); QTRY_COMPARE(newCore.count("/health"),2);
        newCore.answer(1,200,"{}");
        QTRY_COMPARE(probe.core(),omnuv::Reading::Pass);
        const auto at = probe.takenAt();
        newCore.answer(0,503,"{}"); oldCore.answer(0,503,"{}");
        QTest::qWait(150);
        QCOMPARE(probe.core(),omnuv::Reading::Pass);
        QCOMPARE(probe.takenAt(),at);
    }
    void copiedSshCommandUsesTheValidatedInstanceAlias() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        const QString host="rig-7a1b2c3d.internal", id="6f1c2d4e-0000-4000-8000-00000000000a";
        const QString command="ssh -oHostKeyAlias=omnuv-"+id+" ubuntu@"+host;
        s.machines()->replace({machine(qPrintable(id),qPrintable(host))});
        QCOMPARE(s.sshCommand(host,"ubuntu"),command);
        QVERIFY(s.sshCommand(host,"ubuntu\n").isEmpty());
        QVERIFY(s.sshCommand(host+"\n","ubuntu").isEmpty());
        QVERIFY(s.sshCommand("unknown.internal","ubuntu").isEmpty());

        QFile file("/src/app/omnuv/MachineCard.qml"); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(file.readAll());
        const auto begin=text.indexOf("            RowLayout {",text.indexOf("// ---- A plain machine: the ssh line"));
        const auto end=text.indexOf("\n            Label {",begin);
        QVERIFY(begin>=0 && end>begin);
        auto row=text.mid(begin,end-begin).replace("Omnuv.","sample.");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQuickView view;
        view.engine()->rootContext()->setContextProperty("sample",&s);
        QQmlComponent component(view.engine());
        component.setData((R"(import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
Rectangle {
    id: card
    width: 520; height: 66
    property bool shell: true
    property bool stopped: false
    property bool attention: false
    property var model: ({name:"rig",shortHost:"rig",host:"rig-7a1b2c3d.internal",user:"ubuntu"})
    property alias shown: sshLine.text
    QtObject { id: copied; function show() {} }
    ColumnLayout { anchors.fill: parent; anchors.margins: 12
)" + row + "\n}\n}").toUtf8(),QUrl("qrc:/omnuv/SshTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000);
        QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        auto object=component.create(); QVERIFY2(object,qPrintable(component.errorString()));
        view.setContent(QUrl("qrc:/omnuv/SshTest.qml"),&component,object); view.show();
        QTRY_COMPARE(object->property("shown").toString(),command);
        QTest::qWait(150);
        QVERIFY(view.grabWindow().save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+"/ssh.png"));
        s.machines()->replace({machine(qPrintable(id),qPrintable(host)),machine("6f1c2d4e-0000-4000-8000-00000000000b",qPrintable(host.toUpper()))});
        QVERIFY(s.sshCommand(host,"ubuntu").isEmpty());
        s.machines()->replace({machine(qPrintable(id+" "),qPrintable(host))});
        QVERIFY(s.sshCommand(host,"ubuntu").isEmpty());
    }
    void aTrustedReplacementCannotBypassTheGameStreamPin() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto pem = dir.filePath("server.pem"), key = dir.filePath("fixture.key");
        QProcess generate;
        generate.start("openssl",{"req","-newkey","ec","-pkeyopt","ec_paramgen_curve:prime256v1",
            "-x509","-nodes","-days","1","-subj","/CN=fixture","-addext","subjectAltName=IP:127.0.0.1",
            "-keyout",key,"-out",pem});
        QVERIFY(generate.waitForFinished(5000)); QCOMPARE(generate.exitCode(),0);
        const auto leaf = QSslCertificate::fromPath(pem).value(0);
        QVERIFY(!leaf.isNull());
        QFile fixture(key); QVERIFY(fixture.open(QIODevice::ReadOnly));
        auto tls = QSslConfiguration::defaultConfiguration();
        tls.setLocalCertificate(leaf); tls.setPrivateKey(QSslKey(&fixture,QSsl::Ec));
        QSslServer server; server.setSslConfiguration(tls);
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int requests = 0;
        connect(&server,&QTcpServer::pendingConnectionAvailable,&server,[&]() {
            auto* client = server.nextPendingConnection();
            if (!client) return;
            auto respond = [&,client]() {
                if (!client->canReadLine()) return;
                ++requests; client->readAll();
                client->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
            };
            connect(client,&QTcpSocket::readyRead,client,respond);
            respond();
        });

        const auto saved = QSslConfiguration::defaultConfiguration();
        const auto restore = qScopeGuard([&]() { QSslConfiguration::setDefaultConfiguration(saved); });
        auto trusted = saved; trusted.addCaCertificate(leaf);
        QSslConfiguration::setDefaultConfiguration(trusted);
        const auto port = server.serverPort();
        const auto url = QUrl(QString("https://127.0.0.1:%1").arg(port));
        NvHTTP http(NvAddress("127.0.0.1",port),port,leaf,false);
        QCOMPARE(http.openConnectionToString(url,"pair","fixture=one",3000),QString("ok"));
        QCOMPARE(requests,1);
        http.setServerCert(QSslCertificate(IdentityManager::get()->getCertificate()));
        QVERIFY_EXCEPTION_THROWN(http.openConnectionToString(url,"pair","fixture=two",3000),
                                 GfeHttpResponseException);
        QTest::qWait(100);
        QCOMPARE(requests,1);
    }
    void pairingCertificateWaitIsBoundedAgainstSilentLocalPeer() {
        HeldServer server;
        NvComputer computer{};
        computer.activeAddress=NvAddress("127.0.0.1", server.serverPort());
        computer.activeHttpsPort=server.serverPort();
        computer.isNvidiaServerSoftware=false;
        NvPairingManager pairing(&computer); QSslCertificate certificate;
        QElapsedTimer elapsed; elapsed.start();
        QVERIFY_EXCEPTION_THROWN(pairing.pair("7.0.0.0", "1234", certificate, 150), QtNetworkReplyException);
        QVERIFY(elapsed.elapsed() < 3000);
        QVERIFY(!server.calls.isEmpty());
        QVERIFY(certificate.isNull());
        // Zero also cannot disable the deadline through the internal API.
        elapsed.restart();
        QVERIFY_EXCEPTION_THROWN(pairing.pair("7.0.0.0", "1234", certificate, 0), QtNetworkReplyException);
        QVERIFY(elapsed.elapsed() < 3000);
    }
    void pairingCancellationInterruptsTheNativeCertificateWait() {
        HeldServer server; NvComputer computer{};
        computer.activeAddress=NvAddress("127.0.0.1",server.serverPort());
        computer.activeHttpsPort=server.serverPort(); computer.isNvidiaServerSoftware=false;
        auto cancel=std::make_shared<std::atomic_bool>(false);
        NvPairingManager pairing(&computer,cancel); QSslCertificate certificate;
        QTimer::singleShot(50,&server,[cancel]() { cancel->store(true); });
        QElapsedTimer elapsed; elapsed.start();
        QVERIFY_EXCEPTION_THROWN(pairing.pair("7.0.0.0","1234",certificate),QtNetworkReplyException);
        QVERIFY(elapsed.elapsed()<2000); QVERIFY(!server.calls.isEmpty()); QVERIFY(certificate.isNull());
        // Cancellation before the worker starts cannot issue another request.
        const auto requests=server.calls.size();
        QCOMPARE(pairing.pair("7.0.0.0","1234",certificate),NvPairingManager::FAILED);
        QCOMPARE(server.calls.size(),requests);
    }
    // H25: nothing answering is a service that is not running, and says so;
    // an answer this version cannot read is an older service, and says that.
    // H21: an unreachable Core says why, in the network library's words.
    // H22: a 403 is a refusal, not a lost session; only a 401 signs out.
    // H24: a key the overlay would not take was spent or expired; it is not a
    // membership taken away, and the words say which. A refusal that names no
    // key still reads as a membership ended.
    void aSpentKeyIsNotCalledAnEndedMembership() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        auto failing=[](const char* why) {
            return [why](const QString& line) -> QString {
                if (line.startsWith("membership-v1")) return QString::fromUtf8(QJsonDocument(QJsonObject{
                    {"version",1},{"state",3},{"error",why},{"address",""},{"has_identity",true},{"verified",false},
                    {"pending",false},{"revision","r"},{"membership",QJsonValue(QJsonValue::Null)}}).toJson(QJsonDocument::Compact));
                return QStringLiteral("state 3 - - ") + why;
            };
        };
        s.m_tunnel->m_request=failing("unauthorized: invalid setup-key");
        s.m_tunnel->check();
        QVERIFY2(s.m_tunnel->state().contains("already used or has expired"), qPrintable(s.m_tunnel->state()));
        s.m_tunnel->m_request=failing("unauthorized: invalid setup-key: couldn't add peer: setup key is invalid");
        s.m_tunnel->setBusy(true);
        s.m_tunnel->check();
        QVERIFY(s.m_tunnel->state().contains("already used or has expired"));
        QCOMPARE(s.m_tunnel->operationError(), s.m_tunnel->state());
        s.m_tunnel->m_request=failing("unauthorized: permission denied");
        s.m_tunnel->check();
        QVERIFY2(s.m_tunnel->state().contains("no longer a member"), qPrintable(s.m_tunnel->state()));
    }
    void reconcileOnlyTheVerifiedDeviceMissingFromItsNetwork_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<bool>("changed");
        QTest::addColumn<bool>("stop");
        QTest::newRow("revoked") << 200 << QByteArray("[]") << false << true;
        QTest::newRow("other device") << 200 << QByteArray(R"([{"id":"other"}])") << false << true;
        QTest::newRow("includes ours") << 200 << QByteArray(R"([{"id":"device-a"}])") << false << false;
        QTest::newRow("bad row") << 200 << QByteArray("[{}]") << false << false;
        QTest::newRow("wrong document") << 200 << QByteArray("{}") << false << false;
        QTest::newRow("inaccessible") << 403 << QByteArray("[]") << false << false;
        QTest::newRow("new revision") << 200 << QByteArray("[]") << true << false;
    }
    void reconcileOnlyTheVerifiedDeviceMissingFromItsNetwork() {
        QFETCH(int,status); QFETCH(QByteArray,body); QFETCH(bool,changed); QFETCH(bool,stop);
        HeldServer server; FixtureTunnel daemon;
        qputenv("OMNUV_FIXTURE_URL", server.url()); OmnuvSession s; prepare(s);
        daemon.membership = s.networkScope();
        daemon.membership["network_id"] = "network-a";
        daemon.membership["device_id"] = "device-a";
        daemon.hasIdentity = daemon.verified = true;
        daemon.state = 2; daemon.revision = "original";
        s.m_tunnel->m_request = [&](const QString& line) { return daemon.answer(line); };
        // The hidden window has never observed this running service.
        QVERIFY(!s.m_tunnel->connected());
        s.refresh();
        const QByteArray path("/v1/networks/network-a/devices");
        QTRY_VERIFY_WITH_TIMEOUT(server.find(path) >= 0, 1000);
        if (changed) daemon.revision = "new";
        server.answer(server.find(path), status, body);
        QTRY_VERIFY_WITH_TIMEOUT(!s.m_membershipReadPending, 1000);
        QCOMPARE(daemon.commands.contains("stop-v1"), stop);
        QCOMPARE(daemon.commands.contains("enrol-v1"), false);
        QCOMPARE(daemon.commands.contains("resume-v1"), false);
        if (stop) QVERIFY(s.m_tunnel->operationError().contains("no longer lists"));
    }

    void aRefusalDoesNotSignOut() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_token="fixture-token";
        s.refresh();
        QTRY_VERIFY(server.find("/v1/instances?project=a")>=0);
        server.answer(server.find("/v1/instances?project=a"),403,R"({"error":"this project is closing"})");
        QTest::qWait(80);
        QVERIFY2(s.signedIn(), "a 403 signed the person out");
        s.refresh();
        QTRY_VERIFY(server.find("/v1/instances?project=a",server.find("/v1/instances?project=a")+1)>=0);
        server.answer(server.find("/v1/instances?project=a",server.find("/v1/instances?project=a")+1),401,R"({"error":"unauthorized"})");
        QTRY_VERIFY(!s.signedIn());
    }
    void anUnreachableCoreSaysWhy() {
        QTcpServer closed; QVERIFY(closed.listen(QHostAddress::LocalHost)); const auto port=closed.serverPort(); closed.close();
        qputenv("OMNUV_FIXTURE_URL",QStringLiteral("http://127.0.0.1:%1").arg(port).toUtf8()); OmnuvSession s;
        s.signOut(); s.signIn();
        QTRY_VERIFY(s.status().startsWith("Could not reach"));
        QVERIFY2(s.status().contains("refused", Qt::CaseInsensitive), qPrintable(s.status()));
    }
    void aStoppedServiceIsNotCalledOutOfDate() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_tunnel->m_request=[](const QString&) { return QString(); };
        s.fetchDeviceKey();
        QVERIFY2(s.m_tunnel->operationError().contains("not running"), qPrintable(s.m_tunnel->operationError()));
        QVERIFY(!s.m_tunnel->operationError().contains("Update"));
        s.m_tunnel->m_request=[](const QString&) { return QStringLiteral("state 2 - - an answer from another era"); };
        s.fetchDeviceKey();
        QVERIFY2(s.m_tunnel->operationError().contains("Update"), qPrintable(s.m_tunnel->operationError()));
        QCOMPARE(server.count("/v1/networks"),0);
    }
    void enrollmentCauseSurvivesPollingAndClearsOnSuccessfulRetry() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon;
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->check(); s.m_tunnel->join();
        QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        auto networks=server.find("/v1/networks?project=a");
        server.answer(networks,409,R"({"error":"network is still being prepared"})");
        QTRY_VERIFY(!s.m_tunnel->busy());
        const auto problem=s.m_tunnel->operationError();
        QVERIFY(problem.contains("409")); QVERIFY(problem.contains("still being prepared"));
        s.m_tunnel->check(); s.setStatus(QString());
        QCOMPARE(s.m_tunnel->operationError(),problem);
        QVERIFY(s.m_tunnel->state()!=problem); // observations remain independent
        const auto offset=server.calls.size(); s.m_tunnel->join();
        QVERIFY(s.m_tunnel->operationError().isEmpty());
        QTRY_VERIFY(server.find("/v1/networks?project=a",offset)>=0);
        networks=server.find("/v1/networks?project=a",offset);
        server.answer(networks,200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
        server.answer(server.find("/v1/networks/network-a/devices"),200,
            QJsonDocument(QJsonObject{{"id",QJsonDocument::fromJson(server.calls[server.find("/v1/networks/network-a/devices")].body).object().value("attempt_id")},{"setup_key","fixture-only"}, {"command","OmnuvClient enrol fixture-only --management-url https://overlay.test.invalid"}}).toJson());
        QTRY_VERIFY(s.m_tunnel->connected()); QVERIFY(!s.m_tunnel->busy());
        QVERIFY(s.m_tunnel->operationError().isEmpty());
    }
    void enrollmentCreationRefusalRetainsItsCauseAtTheIdleTransition() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        QString idleReason;
        connect(s.m_tunnel,&OmnuvTunnel::changed,this,[&]() {
            if (!s.m_tunnel->busy() && !s.m_tunnel->operationError().isEmpty()) idleReason=s.m_tunnel->state();
        });
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
        server.answer(server.find("/v1/networks/network-a/devices"),403,R"({"error":"device enrollment is not permitted"})");
        QTRY_VERIFY(!s.m_tunnel->busy());
        QVERIFY(idleReason.contains("not permitted")); QVERIFY(idleReason.contains("403"));
        QVERIFY(s.signedIn()); s.m_tunnel->check();
        QVERIFY(s.m_tunnel->operationError().contains("not permitted"));
        s.selectProject("b"); QVERIFY(s.m_tunnel->operationError().isEmpty());
    }
    void incompatibleEnrollmentNetworkListDoesNotCreateADevice() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.fetchDeviceKey(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"({"id":"not-an-array"})");
        QTRY_VERIFY(s.m_tunnel->operationError().contains("cannot read"));
        s.m_tunnel->check(); QVERIFY(s.m_tunnel->operationError().contains("cannot read"));
        for (const auto& call:server.calls) QVERIFY(!call.path.endsWith("/devices"));
    }
    // H17: `signin --as` moves a held token only on Core's word. Silence keeps
    // it; another account's name replaces it; a 401 has already dropped it.
    void signinAsKeepsATokenCoreDidNotAnswerFor() {
        using OmnuvSignIn::HeldToken;
        using OmnuvSignIn::judgeHeldToken;
        QCOMPARE(judgeHeldToken(QString(), true, "a@x.test"), HeldToken::Unknown);
        QCOMPARE(judgeHeldToken(QString(), false, "a@x.test"), HeldToken::Grant);
        QCOMPARE(judgeHeldToken("A@X.test", true, "a@x.test"), HeldToken::Already);
        QCOMPARE(judgeHeldToken("b@x.test", true, "a@x.test"), HeldToken::Replace);
    }

    // H13: the chosen project is kept per Core. Two spellings of one origin
    // share a key; another Core has its own, and none is the shared old one.
    void theChosenProjectIsKeptPerCore() {
        const QString prod = OmnuvSession::projectSettingKey("https://api.omnuv.com");
        QCOMPARE(OmnuvSession::projectSettingKey("HTTPS://API.omnuv.com:443/"), prod);
        QVERIFY(OmnuvSession::projectSettingKey("https://api.test.omnuv.com") != prod);
        QVERIFY(prod != QStringLiteral("omnuv/projectId"));
    }

    void enrollmentAuthenticationFailureOffersSignInAgain() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.fetchDeviceKey(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),401,R"({"error":"device token expired"})");
        QTRY_VERIFY(!s.signedIn()); QVERIFY(s.status().contains("Sign in again"));
        QVERIFY(s.status().contains("expired")); QVERIFY(s.m_tunnel->operationError().contains("401"));
    }
    void anUnverifiedProductionIdentityIsNeverResumedOrMovedWithoutConfirmation() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; daemon.state=2; daemon.hasIdentity=true; daemon.revision="production-existing";
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->check(); QVERIFY(!s.m_tunnel->connected());
        s.m_tunnel->resume(); QVERIFY(!daemon.commands.contains("resume-v1"));
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(!s.networkMovePrompt().isEmpty());
        QVERIFY(s.networkMovePrompt().contains("unverified")); QVERIFY(s.networkMovePrompt().contains("revoke"));
        QCOMPARE(server.count("/v1/networks/network-a/devices"),0);
        s.cancelNetworkMove(); QVERIFY(s.networkMovePrompt().isEmpty());
        QVERIFY(!daemon.commands.contains("enrol-v1")); QCOMPARE(daemon.revision,QString("production-existing"));
        s.selectProject("b"); QVERIFY(!s.m_tunnel->connected()); QVERIFY(!daemon.commands.contains("resume-v1"));
    }
    void explicitMoveUsesTheConfirmedRevisionAndReconfirmsChanges() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; daemon.state=2; daemon.hasIdentity=true; daemon.revision="first-identity";
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(!s.networkMovePrompt().isEmpty());
        const auto second=server.calls.size(); daemon.revision="changed-before-confirmation";
        s.confirmNetworkMove(); QTRY_VERIFY(server.find("/v1/networks?project=a",second)>=0);
        server.answer(server.find("/v1/networks?project=a",second),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(!s.networkMovePrompt().isEmpty()); QCOMPARE(server.count("/v1/networks/network-a/devices"),0);
        const auto third=server.calls.size(); s.confirmNetworkMove();
        QTRY_VERIFY(server.find("/v1/networks?project=a",third)>=0);
        server.answer(server.find("/v1/networks?project=a",third),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
        const auto post=server.find("/v1/networks/network-a/devices");
        const auto attempt=QJsonDocument::fromJson(server.calls[post].body).object().value("attempt_id").toString();
        server.answer(post,200,QJsonDocument(QJsonObject{{"id",attempt},{"setup_key","one-time-only"},
            {"command","OmnuvClient enrol one-time-only --management-url https://overlay.test.invalid"}}).toJson());
        QTRY_VERIFY(s.m_tunnel->connected()); QCOMPARE(daemon.membership.value("device_id").toString(),attempt);
        QVERIFY(s.enrollmentRecovery().isEmpty());
    }
    void anExistingRunningTunnelCannotCompleteAPendingJoinBeforeItsScopeIsChecked() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; daemon.state=2; daemon.hasIdentity=daemon.verified=true;
        daemon.membership=s.networkScope(); daemon.membership["network_id"]="network-a"; daemon.membership["device_id"]="device-a";
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->join(); s.m_tunnel->check();
        QVERIFY(s.m_tunnel->busy()); QVERIFY(!s.m_tunnel->connected());
        QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(s.m_tunnel->connected()); QVERIFY(!s.m_tunnel->busy());
    }
    void onlyTheSelectedAccountDeploymentAndProjectCanReportConnected() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; daemon.state=2; daemon.hasIdentity=daemon.verified=true;
        daemon.membership=s.networkScope(); daemon.membership["network_id"]="network-a"; daemon.membership["device_id"]="device-a";
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->check(); QVERIFY(s.m_tunnel->connected());
        s.selectProject("b"); QVERIFY(!s.m_tunnel->connected());
        s.selectProject("a"); QVERIFY(s.m_tunnel->connected());
        s.m_accountId="account-b"; s.updateNetworkScope(); QVERIFY(!s.m_tunnel->connected());
        s.m_accountId="account-a"; s.m_coreUrl="https://other.example.test"; s.updateNetworkScope(); QVERIFY(!s.m_tunnel->connected());
        QVERIFY(!daemon.commands.contains("resume-v1")); QVERIFY(!daemon.commands.contains("enrol-v1"));
        QCOMPARE(daemon.membership.value("account_id").toString(),QString("account-a"));
    }
    void aMatchingMembershipResumesWithoutCreatingAnotherDevice() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; daemon.hasIdentity=daemon.verified=true;
        daemon.membership=s.networkScope(); daemon.membership["network_id"]="network-a"; daemon.membership["device_id"]="device-a";
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(s.m_tunnel->connected()); QVERIFY(daemon.commands.contains("resume-v1"));
        QCOMPARE(server.count("/v1/networks/network-a/devices"),0);
    }
    void lostEnrollmentResponseKeepsTheSameAttemptAcrossClientRestart() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); const auto path=dir.path()+"/settings.ini";
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); QString first;
        {
            OmnuvSession s; prepare(s); s.m_enrollmentJournal=OmnuvEnrollmentJournal(false,path);
            s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
            server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
            QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
            auto post=server.find("/v1/networks/network-a/devices");
            first=QJsonDocument::fromJson(server.calls[post].body).object().value("attempt_id").toString();
            QVERIFY(!QUuid(first).isNull());
            // The server may have committed; the local response is lost.
            server.answer(post,503,R"({"error":"upstream response lost"})");
            QTRY_VERIFY(!s.m_tunnel->busy()); QVERIFY(s.enrollmentRecovery().contains(first));
        }
        const auto offset=server.calls.size();
        OmnuvSession s; prepare(s); s.m_enrollmentJournal=OmnuvEnrollmentJournal(false,path);
        QVERIFY(s.enrollmentRecovery().contains(first)); s.m_tunnel->join();
        QTRY_VERIFY(server.find("/v1/networks?project=a",offset)>=0);
        server.answer(server.find("/v1/networks?project=a",offset),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices",offset)>=0);
        auto post=server.find("/v1/networks/network-a/devices",offset);
        QCOMPARE(QJsonDocument::fromJson(server.calls[post].body).object().value("attempt_id").toString(),first);
        server.answer(post,409,R"({"error":"a key was already issued; revoke this attempt"})");
        QTRY_VERIFY(s.m_tunnel->operationError().contains("already issued"));
        QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto bytes=file.readAll();
        QVERIFY(bytes.contains(first.toUtf8())); QVERIFY(!bytes.contains("setup_key")); QVERIFY(!bytes.contains("fixture-token"));
    }
    void cancellationFencesALateCreateAndOnlyThenAllowsANewAttempt() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
        auto post=server.find("/v1/networks/network-a/devices");
        const auto attempt=QJsonDocument::fromJson(server.calls[post].body).object().value("attempt_id").toString();
        s.revokePendingEnrollment(); const auto cancel=QByteArray("/v1/networks/network-a/devices/")+attempt.toUtf8();
        QTRY_VERIFY(server.find(cancel)>=0); server.answer(server.find(cancel),204,"");
        QTRY_VERIFY(s.enrollmentRecovery().isEmpty());
        server.answer(post,200,QJsonDocument(QJsonObject{{"id",attempt},{"setup_key","never-persist"},{"command","OmnuvClient enrol never-persist --management-url https://overlay.test.invalid"}}).toJson());
        QTest::qWait(50); QVERIFY(!daemon.commands.contains("enrol-v1"));
        const auto offset=server.calls.size(); s.m_tunnel->join();
        QTRY_VERIFY(server.find("/v1/networks?project=a",offset)>=0);
        server.answer(server.find("/v1/networks?project=a",offset),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices",offset)>=0);
        const auto next=QJsonDocument::fromJson(server.calls[server.find("/v1/networks/network-a/devices",offset)].body).object().value("attempt_id").toString();
        QVERIFY(next!=attempt); QVERIFY(!QUuid(next).isNull());
    }
    void missingDaemonEndsTheWaitAndPreservesTheEnrollmentForRecovery() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        auto scope=s.networkScope(); scope["network_id"]="network-a"; QJsonObject record;
        QVERIFY(s.m_enrollmentJournal.reserve(scope,&record));
        const auto attempt=record.value("membership").toObject().value("device_id").toString();
        const auto before=s.m_enrollmentRequest;
        s.m_tunnel->beginOperation("Joining");
        s.m_tunnel->m_request=[](const QString&) { return QString(); };
        QVERIFY(QMetaObject::invokeMethod(&s.m_tunnel->m_operationDeadline,"timeout"));
        QVERIFY(!s.m_tunnel->busy()); QVERIFY(s.m_tunnel->operationError().contains("not confirmed"));
        QVERIFY(s.enrollmentRecovery().contains(attempt)); QVERIFY(s.m_enrollmentRequest>before);
        s.m_tunnel->check(); QVERIFY(s.m_tunnel->operationError().contains("not confirmed"));
    }
    void unsupportedCancellationKeepsRecoveryDetails() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        auto scope=s.networkScope(); scope["network_id"]="network-a"; QJsonObject record;
        QVERIFY(s.m_enrollmentJournal.reserve(scope,&record));
        const auto id=record.value("membership").toObject().value("device_id").toString();
        s.revokePendingEnrollment(); const auto path=QByteArray("/v1/networks/network-a/devices/")+id.toUtf8();
        QTRY_VERIFY(server.find(path)>=0); server.answer(server.find(path),404,R"({"error":"unknown endpoint"})");
        QTRY_VERIFY(s.m_tunnel->operationError().contains("not confirmed"));
        QVERIFY(s.enrollmentRecovery().contains(id));
    }
    void oldDaemonIsRefusedBeforeAnyEnrollmentRequest() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        QStringList commands;
        s.m_tunnel->m_request=[&](const QString& line) { commands<<line; return line=="state" ? QString("state 2 10.1.2.3 old") : QString("err unknown request"); };
        s.m_tunnel->join(); QVERIFY(s.m_tunnel->operationError().contains("Update"));
        QVERIFY(!s.m_tunnel->connected()); QVERIFY(!commands.contains("resume"));
        for (const auto& call:server.calls) QVERIFY(!call.path.startsWith("/v1/networks"));
    }
    void oldCoreEnrollmentIdIsRetainedForCleanupWithoutChangingTheTunnel() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
        server.answer(server.find("/v1/networks/network-a/devices"),200,QJsonDocument(QJsonObject{{"id","old-generated-id"},{"setup_key","never-persist"},{"command","unused"}}).toJson());
        QTRY_VERIFY(s.m_tunnel->operationError().contains("does not support"));
        QVERIFY(s.enrollmentRecovery().contains("old-generated-id")); QVERIFY(!daemon.commands.contains("enrol-v1"));
    }
    void contextSwitchDuringCleanupNeverDispatchesToTheNewDeployment() {
        HeldServer original, replacement; qputenv("OMNUV_FIXTURE_URL",original.url()); OmnuvSession s; prepare(s);
        auto scope=s.networkScope(); scope["network_id"]="network-a"; QJsonObject record;
        QVERIFY(s.m_enrollmentJournal.reserve(scope,&record)); record["unexpected_device_id"]="old-generated-id";
        const auto member=record.value("membership").toObject();
        QVERIFY(s.m_enrollmentJournal.put(OmnuvEnrollmentJournal::key(member),record));
        s.revokePendingEnrollment(); const auto path=QByteArray("/v1/networks/network-a/devices/")+member.value("device_id").toString().toUtf8();
        QTRY_VERIFY(original.find(path)>=0);
        s.setCoreUrl(QString::fromUtf8(replacement.url()));
        original.answer(original.find(path),204,""); QTest::qWait(50);
        QCOMPARE(replacement.calls.size(),0);
        QCOMPARE(original.count("/v1/devices/old-generated-id"),0);
        QVERIFY(!s.m_enrollmentJournal.records().isEmpty());
    }
    // H14: a join the daemon accepted holds the Core where it is until it is
    // seen to finish; then the switch goes through.
    void aCoreSwitchWaitsForAJoinTheDaemonAccepted() {
        HeldServer original, replacement; qputenv("OMNUV_FIXTURE_URL",original.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon;
        s.m_tunnel->m_request=[&](const QString& line) {
            const auto reply=daemon.answer(line);
            if (line.startsWith("enrol-v1 ")) daemon.state=1; // accepted, still starting
            return reply;
        };
        s.m_tunnel->join(); QTRY_VERIFY(original.find("/v1/networks?project=a")>=0);
        original.answer(original.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(original.find("/v1/networks/network-a/devices")>=0);
        const auto post=original.find("/v1/networks/network-a/devices");
        original.answer(post,200,QJsonDocument(QJsonObject{{"id",QJsonDocument::fromJson(original.calls[post].body).object().value("attempt_id")},
            {"setup_key","fixture-only"},{"command","OmnuvClient enrol fixture-only --management-url https://overlay.test.invalid"}}).toJson());
        QTRY_VERIFY(daemon.commands.contains("enrol-v1")); QVERIFY(s.m_tunnel->joinInFlight());
        const auto before=s.coreUrl();
        s.setCoreUrl(QString::fromUtf8(replacement.url()));
        QCOMPARE(s.coreUrl(),before); QVERIFY(s.status().contains("joining"));
        daemon.state=2; s.m_tunnel->check(); QVERIFY(!s.m_tunnel->busy()); QVERIFY(!s.m_tunnel->joinInFlight());
        s.setCoreUrl(QString::fromUtf8(replacement.url()));
        QCOMPARE(s.coreUrl(),QString::fromUtf8(replacement.url()));
    }

    // H12: the session moves to the address Core names as its own, and only
    // when that address answers for the same account.
    void aCoreIsUsedAtTheAddressItNamesOnlyOnceItAnswersThereForTheSameAccount() {
        QString ended, own;
        canonicalAttempt(200, "account-a", &ended, &own); if (QTest::currentTestFailed()) return;
        QCOMPARE(ended, own);
        canonicalAttempt(200, "account-b", &ended, &own); if (QTest::currentTestFailed()) return;
        QVERIFY2(ended != own, "moved to an address that answered for another account");
        canonicalAttempt(401, "account-a", &ended, &own); if (QTest::currentTestFailed()) return;
        QVERIFY2(ended != own, "moved to an address that refused this token");
    }

    // H5's window half: the signed-in window can switch deployment. That the
    // switch keeps this Core's sign-in is setCoreUrl's own behaviour since 22
    // September, not proved here: a fixture session sends no revocation, so
    // this test could not see one either way.
    void theSwitchDeploymentDialogChangesTheCore() {
        HeldServer original, other; qputenv("OMNUV_FIXTURE_URL",original.url()); OmnuvSession s; prepare(s);
        QFile source("/src/app/omnuv/OmnuvView.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(source.readAll());
        const auto begin=text.lastIndexOf("    Dialog {",text.indexOf("id: switchDeployment"));
        const auto end=text.indexOf("    Dialog {",begin+1); QVERIFY(begin>=0 && end>begin);
        auto dialog=text.mid(begin,end-begin).replace("Omnuv.","sample.").replace("Theme.spacing","8");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQuickView view;
        view.engine()->rootContext()->setContextProperty("sample",&s); QQmlComponent component(view.engine());
        component.setData(("import QtQuick\nimport QtQuick.Controls\nimport QtQuick.Layouts\nRectangle { id: root; width: 900; height: 500; color: \"white\"\n"+dialog+"\n}").toUtf8(),QUrl("qrc:/omnuv/SwitchTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000); QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        auto object=component.create(); QVERIFY2(object,qPrintable(component.errorString()));
        view.setContent(QUrl("qrc:/omnuv/SwitchTest.qml"),&component,object); view.show();
        auto popup=object->findChild<QObject*>("switchDeployment"); QVERIFY(popup); QVERIFY(QMetaObject::invokeMethod(popup,"open"));
        QTRY_VERIFY(popup->property("visible").toBool());
        auto field=object->findChild<QObject*>("deploymentField"); QVERIFY(field);
        QCOMPARE(field->property("text").toString(),s.coreUrl());
        field->setProperty("text",QString::fromUtf8(other.url())); QTest::qWait(50);
        auto shot=view.grabWindow(); QVERIFY(!shot.isNull());
        QVERIFY(shot.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+"/switch-deployment.png"));
        QVERIFY(QMetaObject::invokeMethod(popup,"accept"));
        QTRY_COMPARE(s.coreUrl(),QString::fromUtf8(other.url()));
        // Emptied, the field means production, and production reopens as the
        // empty field rather than as its address.
        QVERIFY(QMetaObject::invokeMethod(popup,"open")); QTRY_VERIFY(popup->property("visible").toBool());
        field->setProperty("text",QString()); QVERIFY(QMetaObject::invokeMethod(popup,"accept"));
        QTRY_COMPARE(s.coreUrl(),QString("https://api.omnuv.com"));
        QVERIFY(QMetaObject::invokeMethod(popup,"open")); QTRY_VERIFY(popup->property("visible").toBool());
        QCOMPARE(field->property("text").toString(),QString());
    }

    // The operator, 25 September 2026: a person is never asked for the
    // address. The first screen's only fields are the account's email and
    // password, nothing on it reads or sets the address, and another
    // deployment is a link.
    void theFirstScreenAsksForNoAddress() {
        QFile source("/src/app/omnuv/OmnuvView.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(source.readAll());
        const auto marker=QString("// ---------------------------------------------------------------- ");
        const auto begin=text.indexOf(marker+"signed out"); QVERIFY(begin>=0);
        const auto end=text.indexOf("// ------",begin+marker.size()); QVERIFY(end>begin);
        const auto screen=text.mid(begin,end-begin);
        QCOMPARE(screen.count("TextField {"),2);
        QVERIFY(screen.contains("objectName: \"emailField\"") && screen.contains("objectName: \"passwordField\""));
        QVERIFY2(!screen.contains("Omnuv.coreUrl"),"the signed-out screen shows or sets the address");
        QVERIFY(screen.contains("objectName: \"anotherDeployment\"") && screen.contains("switchDeployment.open()"));
    }

    // The overlay's address from Core's own field, with a command that names
    // none: the join goes ahead to that address.
    void theManagementAddressIsReadFromItsOwnField() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; QString sent;
        s.m_tunnel->m_request=[&](const QString& line) {
            if (line.startsWith("enrol-v1 ")) sent=QString::fromUtf8(QByteArray::fromBase64(line.section(' ',1).toLatin1()));
            return daemon.answer(line);
        };
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
        const auto post=server.find("/v1/networks/network-a/devices");
        server.answer(post,200,QJsonDocument(QJsonObject{{"id",QJsonDocument::fromJson(server.calls[post].body).object().value("attempt_id")},
            {"setup_key","fixture-only"},{"command","OmnuvClient enrol fixture-only"},{"management_url","https://overlay.field.invalid"}}).toJson());
        QTRY_VERIFY(daemon.commands.contains("enrol-v1"));
        QCOMPARE(QJsonDocument::fromJson(sent.toUtf8()).object().value("management_url").toString(),QString("https://overlay.field.invalid"));
    }

    // The approval page carries the code, so nobody types it; a page that
    // already has a query keeps it; no attempt, no page.
    void theSignInPageCarriesTheCode() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        QCOMPARE(s.signInPage(),QString());
        s.m_verificationUri="https://console.omnuv.com/connect"; s.m_userCode="ABCD-EFGH";
        QCOMPARE(s.signInPage(),QString("https://console.omnuv.com/connect?code=ABCD-EFGH"));
        s.m_userCode="AB CD&x";
        QCOMPARE(s.signInPage(),QString("https://console.omnuv.com/connect?code=AB%20CD%26x"));
        s.m_verificationUri="https://console.omnuv.com/connect?lang=pt"; s.m_userCode="ABCD-EFGH";
        QCOMPARE(s.signInPage(),QString("https://console.omnuv.com/connect?lang=pt&code=ABCD-EFGH"));
    }
    // The waiting screen opens that page by itself, once per code, and again
    // only when asked. Rendered on its own, with the browser intercepted.
    void theWaitingScreenOpensThePageOncePerCode() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        OpenedPages opened; QDesktopServices::setUrlHandler("https",&opened,"open");
        QFile source("/src/app/omnuv/OmnuvView.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(source.readAll());
        const auto begin=text.indexOf("        ColumnLayout {\n            id: waiting");
        const auto tiles=text.indexOf("            // The code, a character to a tile",begin);
        const auto buttons=text.indexOf("            OmnuvButton {\n                objectName: \"openSignInPage\"",tiles);
        const auto cancel=text.indexOf("            OmnuvButton {\n                Layout.alignment: Qt.AlignHCenter\n                text: qsTr(\"Cancel\")",buttons);
        QVERIFY(begin>=0 && tiles>begin && buttons>tiles && cancel>buttons);
        auto screen=(text.mid(begin,tiles-begin)+text.mid(buttons,cancel-buttons)+"        }\n")
            .replace("target: Omnuv","target: sample").replace("Omnuv.","sample.");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQuickView view;
        view.engine()->rootContext()->setContextProperty("sample",&s); QQmlComponent component(view.engine());
        component.setData(("import QtQuick\nimport QtQuick.Controls\nimport QtQuick.Layouts\nItem { width: 600; height: 400\n"+screen+"\n}").toUtf8(),QUrl("qrc:/omnuv/WaitingTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000); QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        std::unique_ptr<QObject> object(component.create()); QVERIFY2(object,qPrintable(component.errorString()));
        s.m_verificationUri="https://console.omnuv.com/connect"; s.m_userCode="ABCD-EFGH"; emit s.pendingChanged();
        QTRY_COMPARE(opened.pages.size(),1);
        QCOMPARE(opened.pages[0].toString(),QString("https://console.omnuv.com/connect?code=ABCD-EFGH"));
        emit s.pendingChanged(); QTest::qWait(50); QCOMPARE(opened.pages.size(),1);
        auto again=object->findChild<QObject*>("openSignInPage"); QVERIFY(again);
        QVERIFY(QMetaObject::invokeMethod(again,"clicked")); QTRY_COMPARE(opened.pages.size(),2);
        s.m_userCode="WXYZ-2345"; emit s.pendingChanged();
        QTRY_COMPARE(opened.pages.size(),3);
        QCOMPARE(opened.pages[2].toString(),QString("https://console.omnuv.com/connect?code=WXYZ-2345"));
        QDesktopServices::unsetUrlHandler("https");
    }

    // Signing in in the window (25 September 2026): the password goes to
    // Core once, the answer is the device token, and it is kept as a browser
    // approval's is. Wrong password, closed account, no answer and empty
    // fields each say their own sentence and leave the window signed out.
    void aPasswordSignsTheWindowIn() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_token.clear(); QVERIFY(!s.signedIn());
        const QByteArray path="/v1/auth/device/password";
        s.signInWithPassword("  buyer@example.test ","pw");
        QTRY_VERIFY(server.find(path)>=0); QVERIFY(s.busy());
        const auto post=server.find(path); QCOMPARE(server.calls[post].method,QByteArray("POST"));
        const auto body=QJsonDocument::fromJson(server.calls[post].body).object();
        QCOMPARE(body["email"].toString(),QString("buyer@example.test"));
        QCOMPARE(body["password"].toString(),QString("pw"));
        QVERIFY(body["client"].toString().startsWith("Omnuv on "));
        server.answer(post,200,R"({"token":"omnuv_pat_fixture","name":"Omnuv on a test"})");
        QTRY_VERIFY(s.signedIn()); QVERIFY(!s.busy());
        QCOMPARE(s.m_token,QString("omnuv_pat_fixture"));
        QTRY_VERIFY(server.find("/v1/me")>=0);
    }
    void aRefusedPasswordSaysWhyAndStaysSignedOut() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_token.clear();
        const QByteArray path="/v1/auth/device/password";
        s.signInWithPassword("buyer@example.test","wrong"); QTRY_VERIFY(server.find(path)>=0);
        server.answer(server.find(path),401,"");
        QTRY_VERIFY(!s.busy()); QVERIFY(!s.signedIn());
        QCOMPARE(s.status(),QString("That email and password do not match."));
        s.signInWithPassword("buyer@example.test","right"); QTRY_VERIFY(server.find(path,server.find(path)+1)>=0);
        server.answer(server.find(path,server.find(path)+1),403,R"({"error":"this account has been closed"})");
        QTRY_VERIFY(!s.busy()); QVERIFY(!s.signedIn());
        QCOMPARE(s.status(),QString("Omnuv did not sign you in: this account has been closed."));
        const int asked=server.count(path);
        s.signInWithPassword("  ","x"); QCOMPARE(s.status(),QString("Enter your email and password."));
        s.signInWithPassword("a@b.test",""); QTest::qWait(50); QCOMPARE(server.count(path),asked);
        QVERIFY(!s.signedIn());
    }

    // The operator, 25 September 2026: a machine is created and torn down
    // from the client. What is offered is Core's list less the public
    // recipes, whose policy is the console's page; the GPUs are eu-west's.
    void offersAreThePrivateRecipesWithTheGpusOnSale(HeldServer& server, OmnuvSession& s) {
        s.loadOffers();
        QTRY_VERIFY(server.find("/v1/recipes")>=0 && server.find("/v1/capacity")>=0);
        server.answer(server.find("/v1/recipes"),200,R"([
            {"id":"steam-gaming","display_name":"Steam · remote gaming rig","description":"Games.","gpu":"required","private_only":true,"vcpus":8,"memory_gb":32,"disk_gb":80},
            {"id":"open-webui","display_name":"Open WebUI","description":"Chat.","gpu":"optional","private_only":false,"vcpus":2,"memory_gb":4,"disk_gb":20}])");
        server.answer(server.find("/v1/capacity"),200,R"([
            {"region":"us-east","gpus":[{"model":"Elsewhere","available":1,"price_per_hour":"9"}]},
            {"region":"eu-west","gpus":[{"model":"RTX 3090","available":1,"price_per_hour":"0.40"},{"model":"RTX 4090","available":0,"price_per_hour":"0.80"}]}])");
        QTRY_COMPARE(s.offers().size(),1);
        const auto offer=s.offers().first().toMap();
        QCOMPARE(offer["id"].toString(),QString("steam-gaming"));
        const auto gpus=offer["gpus"].toList();
        QCOMPARE(gpus.size(),2); QCOMPARE(gpus[0].toMap()["model"].toString(),QString("RTX 3090"));
        QCOMPARE(gpus[1].toMap()["available"].toInt(),0);
    }
    void theWindowOffersAndDeploysAPrivateRecipe() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        offersAreThePrivateRecipesWithTheGpusOnSale(server,s); if (QTest::currentTestFailed()) return;
        QSignalSpy done(&s,&OmnuvSession::deployFinished);
        s.deploy("steam-gaming"," steam ","RTX 3090",1);
        QVERIFY(s.ordering());
        s.deploy("steam-gaming","steam","RTX 3090",1);   // a second press while one is out is not a second machine
        const QByteArray path="/v1/recipes/steam-gaming/deploy?project=a";
        QTRY_VERIFY(server.find(path)>=0); QTest::qWait(50); QCOMPARE(server.count(path),1);
        const auto post=server.find(path); QCOMPARE(server.calls[post].method,QByteArray("POST"));
        const auto body=QJsonDocument::fromJson(server.calls[post].body).object();
        QCOMPARE(body["name"].toString(),QString("steam"));
        QCOMPARE(body["gpu"].toObject()["model"].toString(),QString("RTX 3090"));
        QCOMPARE(body["gpu"].toObject()["count"].toInt(),1);
        QVERIFY(!body.contains("provider"));
        server.answer(post,200,R"({"id":"d-1","instance_id":"i-1","status":"Deploying"})");
        QTRY_COMPARE(done.size(),1); QVERIFY(done[0][0].toBool()); QVERIFY(!s.ordering());
        QVERIFY(done[0][1].toString().contains("steam"));
    }
    // "How many" above one is a group, held whole: the recipe rides in the
    // request, and the machines' names are the name, numbered.
    void aDeployOfSeveralIsAGroupOfTheRecipe() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        QSignalSpy done(&s,&OmnuvSession::deployFinished);
        const QByteArray path="/v1/instance-groups?project=a";
        s.deploy("steam-gaming","steam","RTX 3090",3); QVERIFY(s.ordering());
        QTRY_VERIFY(server.find(path)>=0);
        QCOMPARE(server.count("/v1/recipes/steam-gaming/deploy?project=a"),0);
        const auto post=server.find(path); QCOMPARE(server.calls[post].method,QByteArray("POST"));
        const auto body=QJsonDocument::fromJson(server.calls[post].body).object();
        QCOMPARE(body["recipe"].toString(),QString("steam-gaming"));
        QCOMPARE(body["name"].toString(),QString("steam"));
        QCOMPARE(body["count"].toInt(),3);
        QCOMPARE(body["gpu"].toObject()["model"].toString(),QString("RTX 3090"));
        QCOMPARE(body["gpu"].toObject()["count"].toInt(),1);
        QVERIFY(!body.contains("vcpus") && !body.contains("image"));   // the recipe's, never the client's
        server.answer(post,201,R"({"id":"g-1","phase":"holding","count":3})");
        QTRY_COMPARE(done.size(),1); QVERIFY(done[0][0].toBool()); QVERIFY(!s.ordering());
        QVERIFY2(done[0][1].toString().contains("steam-1") && done[0][1].toString().contains("steam-3"),qPrintable(done[0][1].toString()));
        // Refused whole, in Core's words; and a count below one is not sent.
        s.deploy("steam-gaming","steam","RTX 3090",2); QTRY_VERIFY(server.find(path,post+1)>=0);
        server.answer(server.find(path,post+1),400,R"({"error":"groups of machines are not offered yet"})");
        QTRY_COMPARE(done.size(),2); QVERIFY(!done[1][0].toBool());
        QCOMPARE(done[1][1].toString(),QString("groups of machines are not offered yet"));
        s.deploy("steam-gaming","steam","RTX 3090",0);
        QCOMPARE(done.size(),3); QVERIFY(!done[2][0].toBool());
    }
    void aRefusedOrUnansweredDeploySaysSo() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        QSignalSpy done(&s,&OmnuvSession::deployFinished);
        const QByteArray path="/v1/recipes/steam-gaming/deploy?project=a";
        s.deploy("steam-gaming","steam","RTX 3090",1); QTRY_VERIFY(server.find(path)>=0);
        server.answer(server.find(path),409,R"({"error":"No RTX 3090 is free right now."})");
        QTRY_COMPARE(done.size(),1); QVERIFY(!done[0][0].toBool());
        QCOMPARE(done[0][1].toString(),QString("No RTX 3090 is free right now."));
        s.deploy("steam-gaming","steam","RTX 3090",1); QTRY_VERIFY(server.find(path,server.find(path)+1)>=0);
        server.calls[server.find(path,server.find(path)+1)].socket->abort();
        QTRY_COMPARE(done.size(),2); QVERIFY(!done[1][0].toBool());
        QVERIFY2(done[1][1].toString().contains("may or may not exist"),qPrintable(done[1][1].toString()));
        s.deploy("steam-gaming","  ","RTX 3090",1);
        QCOMPARE(done.size(),3); QVERIFY(!done[2][0].toBool());
    }
    // **One call, by the machine's id** (the Instances redesign, section 5):
    // an app's machine and a plain one alike go as `DELETE /v1/instances/{id}`,
    // which ends the app's deployment in Core's own transaction; the list of
    // deployments is never read for it. Deleting what is already gone (404)
    // is what was asked for.
    void deleteTakesAMachineAwayByItsId() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_machines->replace(QJsonArray{
            QJsonObject{{"id","i-1"},{"name","steam"},{"status","Running"},{"app",QJsonObject{{"deployment_id","d-1"},{"name","Steam"},{"status","Running"}}}},
            QJsonObject{{"id","i-2"},{"name","plain"},{"status","Running"}}});
        QSignalSpy done(&s,&OmnuvSession::deleteFinished);
        s.deleteMachine(0,"steam",false);
        QTRY_VERIFY(server.find("/v1/instances/i-1?project=a")>=0);
        const auto del=server.find("/v1/instances/i-1?project=a");
        QCOMPARE(server.calls[del].method,QByteArray("DELETE"));
        server.answer(del,202,"{}");
        QTRY_COMPARE(done.size(),1); QVERIFY(done[0][0].toBool()); QVERIFY(done[0][1].toString().contains("steam"));
        s.deleteMachine(1,"plain",false);
        QTRY_VERIFY(server.find("/v1/instances/i-2?project=a")>=0);
        const auto inst=server.find("/v1/instances/i-2?project=a");
        QCOMPARE(server.calls[inst].method,QByteArray("DELETE"));
        server.answer(inst,404,R"({"error":"not found"})");
        QTRY_COMPARE(done.size(),2); QVERIFY(done[1][0].toBool());
        QCOMPARE(server.count("/v1/deployments?project=a"),0);
        for (const auto& call:server.calls) QVERIFY2(!call.path.startsWith("/v1/deployments/"),call.path.constData());
    }
    // A saved streaming host is kept only for the machine it was made for
    // (3 October 2026: a rig re-made under its old name never came online,
    // because Play reused the deleted rig's entry). One from before this was
    // recorded is kept while it answers, and taken away when it does not.
    void aSavedStreamHostIsKeptOnlyForItsOwnMachine() {
        QVERIFY(OmnuvSession::keepStreamHost("m-1","m-1",false));
        QVERIFY(OmnuvSession::keepStreamHost("m-1","m-1",true));
        QVERIFY(!OmnuvSession::keepStreamHost("m-old","m-new",true));
        QVERIFY(!OmnuvSession::keepStreamHost("m-old","m-new",false));
        QVERIFY(OmnuvSession::keepStreamHost("","m-1",true));
        QVERIFY(!OmnuvSession::keepStreamHost("","m-1",false));
        QVERIFY(!OmnuvSession::keepStreamHost("","",true));
    }
    // Everything connects to Core's private_host when it sends one (0229:
    // <machine uuid>.<project uuid>.<domain>), and to private_name when it
    // does not; the card still shows the short name.
    void aMachineIsReachedByItsNameById() {
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id","i-1"},{"name","gaming"},{"status","Running"},
                        {"private_name","gaming-53746c3e.internal"},
                        {"private_host","54aec33e-ff17-40af-9d24-b7403258f8c5.53746c3e-7218-47de-a9a2-bef3b91a2cc0.cloud.omnuv.example"}},
            QJsonObject{{"id","i-2"},{"name","older"},{"status","Running"},{"private_name","older-53746c3e.internal"}}});
        const int host=m.roleNames().key("host",-1), shortHost=m.roleNames().key("shortHost",-1);
        QVERIFY(host>=0 && shortHost>=0);
        QCOMPARE(m.hostAt(0),QString("54aec33e-ff17-40af-9d24-b7403258f8c5.53746c3e-7218-47de-a9a2-bef3b91a2cc0.cloud.omnuv.example"));
        QCOMPARE(m.data(m.index(0),shortHost).toString(),QString("gaming-53746c3e.internal"));
        QCOMPARE(m.hostAt(1),QString("older-53746c3e.internal"));
    }
    // The card's workload mark (3 October 2026), from what the view already
    // carries: the Ollama image a chat, a web port a page, a stream a game,
    // then Windows, a GPU, Linux; and a GPU flagged whatever the mark.
    void theCardNamesItsWorkload() {
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id","1"},{"name","a"},{"image","ubuntu-26.04-ollama"},{"web_port",8080},{"gpu",QJsonObject{{"model","RTX 3090"},{"count",1}}}},
            QJsonObject{{"id","2"},{"name","b"},{"image","ubuntu-26.04"},{"web_port",3000}},
            QJsonObject{{"id","3"},{"name","c"},{"image","ubuntu-26.04-gaming"},{"stream_app","Desktop"},{"gpu",QJsonObject{{"model","RTX 3090"}}}},
            QJsonObject{{"id","4"},{"name","d"},{"image","windows-server-2025"},{"os_family","windows"}},
            QJsonObject{{"id","5"},{"name","e"},{"image","ubuntu-26.04-nvidia"},{"os_family","linux"},{"gpu",QJsonObject{{"model","RTX 3090"}}}},
            QJsonObject{{"id","6"},{"name","f"},{"image","ubuntu-26.04"},{"os_family","linux"}}});
        const int w=m.roleNames().key("workload",-1), g=m.roleNames().key("hasGpu",-1);
        QVERIFY(w>=0 && g>=0);
        const QStringList want{"chat","web","game","windows","gpu","linux"};
        for (int i=0;i<want.size();++i) QCOMPARE(m.data(m.index(i),w).toString(),want[i]);
        QCOMPARE(m.data(m.index(0),g),QVariant(true));
        QCOMPARE(m.data(m.index(1),g),QVariant(false));
        QCOMPARE(m.data(m.index(2),g),QVariant(true));
    }
    // **A Windows machine says so** (the operator, 4 October 2026): the OS
    // outranks Core's mark only for Windows, Linux reads as before, and a
    // machine nothing describes is a plain display, never Tux. The web's
    // markFor (console-shared/src/marks.ts) holds the same table.
    void theTileSaysWindows() {
        const QList<std::tuple<QString,QString,QString>> table{
            {"game","windows","windows"}, {"chat","windows","windows"}, {"gpu","windows","windows"}, {"","windows","windows"},
            {"game","linux","game"}, {"chat","linux","chat"}, {"web","linux","web"}, {"gpu","linux","gpu"},
            {"linux","linux","linux"}, {"toaster","linux","linux"}, {"windows","linux","linux"},
            {"linux","","linux"}, {"windows","","windows"}, {"game","","game"},
            {"","","machine"}, {"toaster","","machine"}, {"linux","freebsd","machine"}, {"chat","freebsd","chat"}};
        for (const auto& [mark, os, want] : table)
            QVERIFY2(MachineModel::markFor(mark, os) == want, qPrintable(mark + "/" + os));
        // Core's mark for a Windows gaming rig is its app's, `game`; the card draws Windows.
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id","w"},{"name","win-rig"},{"mark","game"},{"os_family","windows"},{"stream_app","Desktop"},{"gpu",QJsonObject{{"model","RTX 3090"}}}},
            QJsonObject{{"id","l"},{"name","rig"},{"mark","game"},{"os_family","linux"},{"stream_app","Desktop"}}});
        const int w=m.roleNames().key("workload",-1), g=m.roleNames().key("hasGpu",-1);
        QCOMPARE(m.data(m.index(0),w).toString(),QString("windows"));
        QCOMPARE(m.data(m.index(0),g),QVariant(true));
        QCOMPARE(m.data(m.index(1),w).toString(),QString("game"));
    }
    // **A stage of a model on several machines** (D8, 0265): its number, how
    // many, and its provider's public name, else its region; nothing for a
    // machine that is no stage, nor from a Core that sends none.
    void theCardSaysWhichStage() {
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id","s1"},{"name","split-1"},{"status","Running"},
                        {"stage",QJsonObject{{"n",1},{"of",2},{"region","eu-west"},{"provider","Pluto"}}}},
            QJsonObject{{"id","s2"},{"name","split-2"},{"status","Running"},
                        {"stage",QJsonObject{{"n",2},{"of",2},{"region","eu-west"}}}},
            QJsonObject{{"id","plain"},{"name","plain"},{"status","Running"}},
            QJsonObject{{"id","s3"},{"name","away-1"},{"status","Running"},
                        {"stage",QJsonObject{{"n",1},{"of",2},{"region","eu-west"},{"degraded",true}}}}});
        const int role=m.roleNames().key("stage",-1); QVERIFY2(role>=0,"no role named stage");
        QCOMPARE(m.data(m.index(3),role).toString(),QString("Stage 1 of 2 · eu-west · the model is restarting"));
        QCOMPARE(m.data(m.index(0),role).toString(),QString("Stage 1 of 2 · Pluto"));
        QCOMPARE(m.data(m.index(1),role).toString(),QString("Stage 2 of 2 · eu-west"));
        QCOMPARE(m.data(m.index(2),role).toString(),QString());
    }
    // **A machine names its group by id** (omnuv 4a708fa4): what the card's
    // "Machine group" opens; nothing for a machine made alone or from a Core
    // that sends none.
    void theCardKnowsItsGroup() {
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id","a"},{"name","member"},{"status","Running"},{"group","0b5c3c9e-6f1d-4a57-9a51-2d1f4f0c8e11"}},
            QJsonObject{{"id","b"},{"name","alone"},{"status","Running"}}});
        const int role=m.roleNames().key("group",-1); QVERIFY2(role>=0,"no role named group");
        QCOMPARE(m.data(m.index(0),role).toString(),QString("0b5c3c9e-6f1d-4a57-9a51-2d1f4f0c8e11"));
        QCOMPARE(m.data(m.index(1),role).toString(),QString());
    }
    // **The group sheet says what the buyer console says** (console-shared's
    // groups.ts): a held group can be cancelled and says when its hold ends;
    // a degraded one cannot, and says why; a phase this client does not know
    // is shown as Core's word.
    void aGroupSheetSaysItsPhaseInTheConsolesWords() {
        const QJsonArray members{QJsonObject{{"id","m1"},{"name","llm-1"},{"status","Stopped"},{"prepared",true}},
                                 QJsonObject{{"id","m2"},{"name","llm-2"},{"status","Starting"},{"prepared",false}}};
        QJsonObject held{{"id","g"},{"name","llm"},{"count",2},{"prepared",1},{"policy","gang"},
                         {"phase","holding"},{"hold_expires_at","2026-12-02T12:00:00Z"},{"members",members}};
        auto v=OmnuvSession::groupView(held);
        QCOMPARE(v["label"].toString(),QString("Held"));
        QVERIFY(v["cancellable"].toBool());
        QCOMPARE(v["prepared"].toString(),QString("1 of 2 prepared"));
        QCOMPARE(v["policy"].toString(),QString("All or nothing"));
        QVERIFY2(v["holdEnds"].toString().startsWith("A group not ready by "),qPrintable(v["holdEnds"].toString()));
        QCOMPARE(v["members"].toList().size(),2);
        QCOMPARE(v["members"].toList()[1].toMap()["status"].toString(),QString("Starting"));

        QJsonObject away=held; away["phase"]="degraded"; away["policy"]="repair";
        away["decided_because"]="llm-2 was lost; it is being placed again";
        v=OmnuvSession::groupView(away);
        QCOMPARE(v["label"].toString(),QString("Needs attention"));
        QVERIFY2(!v["cancellable"].toBool(),"a group past its hold offered Cancel hold");
        QVERIFY(v["holdEnds"].toString().isEmpty());
        QCOMPARE(v["because"].toString(),QString("llm-2 was lost; it is being placed again"));
        QCOMPARE(v["policy"].toString(),QString("Repairs a machine that fails to start"));

        QJsonObject later=held; later["phase"]="resizing";
        v=OmnuvSession::groupView(later);
        QCOMPARE(v["label"].toString(),QString("resizing"));
        QVERIFY(!v["cancellable"].toBool());
    }
    // **Read and cancelled by its id, in this project**, and nothing sent for
    // an id that is not one: it goes into a path.
    void aGroupIsReadAndCancelledByItsId() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s); s.m_projectId="a";
        const QString id="0b5c3c9e-6f1d-4a57-9a51-2d1f4f0c8e11";
        const QByteArray path="/v1/instance-groups/"+id.toUtf8()+"?project=a";
        QSignalSpy loaded(&s,&OmnuvSession::groupLoaded), failed(&s,&OmnuvSession::groupFailed);
        // Nothing at all is sent for these: a path Qt normalises (`..`) would
        // otherwise leave the groups' prefix and ask for something else.
        const int quiet=server.calls.size();
        s.loadGroup("../instances");
        s.cancelGroup("x?project=b","llm");
        QTest::qWait(100);
        for (int i=quiet;i<server.calls.size();++i)
            QVERIFY2(server.calls[i].path=="/v1/me",server.calls[i].path.constData()); // the session's own start

        s.loadGroup(id);
        QTRY_VERIFY(server.find(path)>=0);
        QCOMPARE(server.calls[server.find(path)].method,QByteArray("GET"));
        server.answer(server.find(path),200,R"({"id":"0b5c3c9e-6f1d-4a57-9a51-2d1f4f0c8e11","name":"llm","count":2,"prepared":2,"phase":"running","members":[]})");
        QTRY_COMPARE(loaded.count(),1);
        QCOMPARE(loaded.at(0).at(0).toString(),id);
        QCOMPARE(loaded.at(0).at(1).toMap()["label"].toString(),QString("Running"));

        const int before=server.calls.size();
        s.cancelGroup(id,"llm");
        QTRY_VERIFY(server.calls.size()>before);
        QCOMPARE(server.calls[before].method,QByteArray("DELETE")); QCOMPARE(server.calls[before].path,path);
        QSignalSpy acted(&s,&OmnuvSession::actionFinished);
        server.answer(before,409,R"({"error":"the group has committed; delete its machines one by one"})");
        QTRY_COMPARE(acted.count(),1);
        QVERIFY(!acted.at(0).at(0).toBool());
        QVERIFY2(acted.at(0).at(1).toString().contains("committed"),qPrintable(acted.at(0).at(1).toString()));
        // Read again after the answer, whatever it was.
        QTRY_VERIFY(server.find(path,before+1)>=0);
        QCOMPARE(failed.count(),0);
    }
    // Core's `protected` (0195, D26) reaches the card as `protected`. An older
    // Core sends nothing, which is not protected.
    void theCardReadsProtectionFromTheView() {
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id","i-1"},{"name","kept"},{"status","Running"},{"protected",true}},
            QJsonObject{{"id","i-2"},{"name","loose"},{"status","Running"},{"protected",false}},
            QJsonObject{{"id","i-3"},{"name","older"},{"status","Running"}}});
        const int role=m.roleNames().key("protected",-1); QVERIFY2(role>=0,"no role named protected");
        QCOMPARE(m.data(m.index(0),role),QVariant(true));
        QCOMPARE(m.data(m.index(1),role),QVariant(false));
        QCOMPARE(m.data(m.index(2),role),QVariant(false));
    }
    // A protected machine goes only with its owner's confirmation, and only a
    // protected one asks Core to clear it: `unprotect=true` when the person
    // confirmed a protected machine and the machine is protected now. A
    // recipe's machine goes as its deployment, whose removal clears it in
    // Core, and that request carries nothing.
    void aProtectedMachineGoesOnlyWithItsOwnersConfirmation_data() {
        QTest::addColumn<bool>("isProtected"); QTest::addColumn<bool>("confirmed");
        QTest::addColumn<QString>("project"); QTest::addColumn<bool>("app");
        QTest::addColumn<QByteArray>("path");
        QTest::newRow("protected, confirmed")<<true<<true<<"a"<<false<<QByteArray("/v1/instances/i-1?project=a&unprotect=true");
        QTest::newRow("protected, confirmed, default project")<<true<<true<<""<<false<<QByteArray("/v1/instances/i-1?unprotect=true");
        QTest::newRow("not protected")<<false<<false<<"a"<<false<<QByteArray("/v1/instances/i-1?project=a");
        QTest::newRow("not protected, the dialog said it was")<<false<<true<<"a"<<false<<QByteArray("/v1/instances/i-1?project=a");
        QTest::newRow("protected, not told")<<true<<false<<"a"<<false<<QByteArray("/v1/instances/i-1?project=a");
        // An app's machine goes the same way, by its id (section 5).
        QTest::newRow("protected, an app, confirmed")<<true<<true<<"a"<<true<<QByteArray("/v1/instances/i-1?project=a&unprotect=true");
    }
    void aProtectedMachineGoesOnlyWithItsOwnersConfirmation() {
        QFETCH(bool,isProtected); QFETCH(bool,confirmed); QFETCH(QString,project);
        QFETCH(bool,app); QFETCH(QByteArray,path);
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s); s.m_projectId=project;
        QJsonObject machine{{"id","i-1"},{"name","kept"},{"status","Running"},{"protected",isProtected}};
        if (app) machine["app"]=QJsonObject{{"deployment_id","d-1"},{"name","Ollama"},{"status","Running"}};
        s.m_machines->replace(QJsonArray{machine});
        QSignalSpy done(&s,&OmnuvSession::deleteFinished);
        QVERIFY(QMetaObject::invokeMethod(&s,"deleteMachine",Q_ARG(int,0),Q_ARG(QString,QStringLiteral("kept")),Q_ARG(bool,confirmed)));
        QTRY_VERIFY(server.find(path)>=0);
        QTest::qWait(50);
        int deletes=0; for (const auto& call:server.calls) if (call.method=="DELETE") ++deletes;
        QCOMPARE(deletes,1); QCOMPARE(server.calls[server.find(path)].method,QByteArray("DELETE"));
        server.answer(server.find(path),202,"{}");
        QTRY_COMPARE(done.size(),1); QVERIFY(done[0][0].toBool());
    }
    // Core refuses a protected machine's delete that did not ask to clear it,
    // and says why (409). The person reads Core's sentence, not a code.
    void aRefusedDeleteSaysCoresReason() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_machines->replace(QJsonArray{QJsonObject{{"id","i-1"},{"name","kept"},{"status","Running"},{"protected",true}}});
        QSignalSpy done(&s,&OmnuvSession::deleteFinished);
        QVERIFY(QMetaObject::invokeMethod(&s,"deleteMachine",Q_ARG(int,0),Q_ARG(QString,QStringLiteral("kept")),Q_ARG(bool,false)));
        QTRY_VERIFY(server.find("/v1/instances/i-1?project=a")>=0);
        const QString said="this machine is protected against deletion; delete it with unprotect=true to clear its protection and remove it";
        server.answer(server.find("/v1/instances/i-1?project=a"),409,QJsonDocument(QJsonObject{{"error",said}}).toJson());
        QTRY_COMPARE(done.size(),1); QVERIFY(!done[0][0].toBool());
        QCOMPARE(done[0][1].toString(),said); QVERIFY(!s.ordering());
    }
    // The confirmation is for the machine it named. The list refreshes under
    // an open dialog, so the row it was opened on can hold another machine by
    // the time it is accepted; nothing is asked of Core then.
    void aConfirmationIsForTheMachineItNamed() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_machines->replace(QJsonArray{QJsonObject{{"id","i-2"},{"name","other"},{"status","Running"},{"protected",true}}});
        QSignalSpy done(&s,&OmnuvSession::deleteFinished);
        QVERIFY(QMetaObject::invokeMethod(&s,"deleteMachine",Q_ARG(int,0),Q_ARG(QString,QStringLiteral("kept")),Q_ARG(bool,true)));
        QTRY_COMPARE(done.size(),1); QVERIFY(!done[0][0].toBool());
        QVERIFY2(done[0][1].toString().contains("kept"),qPrintable(done[0][1].toString()));
        QTest::qWait(50);
        QCOMPARE(server.find("/v1/deployments?project=a"),-1);
        for (const auto& call:server.calls) QVERIFY(call.method!="DELETE");
        QVERIFY(!s.ordering());
    }
    // The confirmation is for the machine it was opened on, by its id (3
    // October 2026). A machine made again under the old name and listed where
    // the confirmed one was passes a name check; the id finds the confirmed
    // one wherever it moved, and nothing is asked of the other.
    void aConfirmationFindsItsMachineByIdNotByRow() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_machines->replace(QJsonArray{
            QJsonObject{{"id","i-new"},{"name","gaming"},{"status","Running"}},
            QJsonObject{{"id","i-old"},{"name","gaming"},{"status","Running"}}});
        QSignalSpy done(&s,&OmnuvSession::deleteFinished);
        QVERIFY(QMetaObject::invokeMethod(&s,"deleteMachine",Q_ARG(int,0),Q_ARG(QString,QStringLiteral("gaming")),
                                          Q_ARG(bool,false),Q_ARG(QString,QStringLiteral("i-old"))));
        QTRY_VERIFY(server.find("/v1/instances/i-old?project=a")>=0);
        QCOMPARE(server.count("/v1/instances/i-new?project=a"),0);
        server.answer(server.find("/v1/instances/i-old?project=a"),202,"{}");
        QTRY_COMPARE(done.size(),1);
        // And one no longer listed at all is refused, not guessed at.
        s.m_machines->replace(QJsonArray{QJsonObject{{"id","i-new"},{"name","gaming"},{"status","Running"}}});
        QVERIFY(QMetaObject::invokeMethod(&s,"deleteMachine",Q_ARG(int,0),Q_ARG(QString,QStringLiteral("gaming")),
                                          Q_ARG(bool,false),Q_ARG(QString,QStringLiteral("i-old"))));
        QTRY_COMPARE(done.size(),2); QVERIFY(!done[1][0].toBool());
        QCOMPARE(server.count("/v1/instances/i-new?project=a"),0);
    }
    // The confirmation itself, rendered on its own (section 5): it lists what
    // goes, opens on Cancel, and on a protected machine its button waits for
    // the owner's box; only a ticked box asks Core to clear the protection.
    void theDeleteDialogNamesTheProtectionAndOnlyThenClearsIt() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_machines->replace(QJsonArray{
            QJsonObject{{"id","i-1"},{"name","kept"},{"status","Running"},{"protected",true}},
            QJsonObject{{"id","i-2"},{"name","loose"},{"status","Running"},{"protected",false}}});
        QFile source("/src/app/omnuv/OmnuvView.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(source.readAll());
        const auto begin=text.indexOf("    // Taking a machine away");
        const auto end=text.indexOf("    Dialog {",text.indexOf("    Dialog {",begin)+1); QVERIFY(begin>=0 && end>begin);
        auto dialog=text.mid(begin,end-begin).replace("Omnuv.","sample.");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQuickView view;
        view.engine()->rootContext()->setContextProperty("sample",&s); QQmlComponent component(view.engine());
        component.setData(("import QtQuick\nimport QtQuick.Controls\nimport QtQuick.Layouts\nRectangle { id: root; width: 900; height: 500; color: \"white\"\n"+dialog+"\n}").toUtf8(),QUrl("qrc:/omnuv/DeleteTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000); QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        auto object=component.create(); QVERIFY2(object,qPrintable(component.errorString()));
        view.setContent(QUrl("qrc:/omnuv/DeleteTest.qml"),&component,object); view.show();
        auto popup=object->findChild<QObject*>("deleteMachineDialog"); QVERIFY(popup);
        auto box=object->findChild<QObject*>("deleteProtection"); QVERIFY(box);
        auto confirm=object->findChild<QObject*>("deleteConfirm"); QVERIFY(confirm);
        QSignalSpy done(&s,&OmnuvSession::deleteFinished);

        popup->setProperty("row",0); popup->setProperty("targetName",QStringLiteral("kept")); popup->setProperty("targetProtected",true);
        popup->setProperty("losses",QStringList{"The instance's disk, 40 GiB","Its address on your private network"});
        QVERIFY(QMetaObject::invokeMethod(popup,"open")); QTRY_VERIFY(popup->property("visible").toBool());
        QTRY_VERIFY(box->property("visible").toBool());
        QVERIFY(!confirm->property("enabled").toBool());
        QCOMPARE(confirm->property("text").toString(),QString("Delete kept"));
        QTest::qWait(100);
        auto shot=view.grabWindow(); QVERIFY(!shot.isNull());
        QVERIFY(shot.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+"/delete-protected.png"));
        QVERIFY(box->setProperty("checked",true));
        QTRY_VERIFY(confirm->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(popup,"accept"));
        QTRY_VERIFY(server.find("/v1/instances/i-1?project=a&unprotect=true")>=0);
        server.answer(server.find("/v1/instances/i-1?project=a&unprotect=true"),202,"{}");
        QTRY_COMPARE(done.size(),1);

        popup->setProperty("row",1); popup->setProperty("targetName",QStringLiteral("loose")); popup->setProperty("targetProtected",false);
        QVERIFY(QMetaObject::invokeMethod(popup,"open")); QTRY_VERIFY(popup->property("visible").toBool());
        QVERIFY(!box->property("visible").toBool()); QVERIFY(!box->property("checked").toBool());
        QTRY_VERIFY(confirm->property("enabled").toBool());
        // Cancel first and the action last, on every platform (the parity
        // sheet: Windows' own layout put Delete first). Linux's native order
        // is already Cancel first, so the position alone could not fail here:
        // the layout itself is pinned, the one order on every platform.
        auto cancel=qobject_cast<QQuickItem*>(object->findChild<QObject*>("deleteCancel")); QVERIFY(cancel);
        auto action=qobject_cast<QQuickItem*>(confirm); QVERIFY(action);
        QVERIFY(cancel->mapToScene(QPointF(0,0)).x() < action->mapToScene(QPointF(0,0)).x());
        auto footer=popup->property("footer").value<QObject*>(); QVERIFY(footer);
        QCOMPARE(footer->property("buttonLayout").toInt(),1); // DialogButtonBox.MacLayout
        QVERIFY(QMetaObject::invokeMethod(confirm,"click"));
        QTRY_VERIFY(server.find("/v1/instances/i-2?project=a")>=0);
        QTest::qWait(300);
        QCOMPARE(server.count("/v1/instances/i-2?project=a"),1);
        QCOMPARE(server.count("/v1/instances/i-2?project=a&unprotect=true"),0);
        QCOMPARE(server.count("/v1/deployments?project=a"),0);
    }
    // **The deploy flow, rendered on its own** (the Instances redesign, step
    // 8): it reads Core's catalogue, dims what cannot be had, and Deploy sends
    // one `POST /v1/deploy` with a key minted when step 2 opened; Core's
    // refusal lands beside the field it names, and the retry sends the same
    // key, so a dropped answer can never rent a second machine.
    void theDeployDialogSendsWhatItShows() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        QFile source("/src/app/omnuv/DeployDialog.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        auto text=QString::fromUtf8(source.readAll());
        const auto begin=text.indexOf("\nDialog {"); QVERIFY(begin>=0);
        auto dialog=text.mid(begin).replace("target: Omnuv","target: sample").replace("Omnuv.","sample.");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQuickView view;
        view.engine()->rootContext()->setContextProperty("sample",&s); QQmlComponent component(view.engine());
        component.setData(("import QtQuick\nimport QtQuick.Controls\nimport QtQuick.Layouts\nRectangle { id: root; width: 900; height: 800; color: \"white\"\n"+dialog+"\n}").toUtf8(),QUrl("qrc:/omnuv/DeployTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000); QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        auto object=component.create(); QVERIFY2(object,qPrintable(component.errorString()));
        view.setContent(QUrl("qrc:/omnuv/DeployTest.qml"),&component,object); view.show();
        auto popup=object->findChild<QObject*>("deployFlow"); QVERIFY(popup); QVERIFY(QMetaObject::invokeMethod(popup,"open"));
        QTRY_VERIFY(popup->property("visible").toBool());
        QTRY_VERIFY(server.find("/v1/catalog/deployables")>=0 && server.find("/v1/capacity")>=0);
        server.answer(server.find("/v1/catalog/deployables"),200,R"([
            {"kind":"recipe","group":"apps","id":"ollama-openwebui","name":"Ollama + Open WebUI","mark":"chat","summary":"Chat.","gpu":"optional",
             "sizes":[{"id":"recipe","name":"Recipe size","vcpus":4,"memory_gib":8,"disk_gib":60}],"typical_secs":190,"available":true},
            {"kind":"image","group":"plain","id":"ubuntu-26.04","name":"Ubuntu 26.04 LTS","mark":"linux","summary":"Ubuntu.","gpu":"optional",
             "sizes":[{"id":"small","name":"Small","vcpus":2,"memory_gib":4,"disk_gib":40,"price_per_hour":"0.03"}],"available":true},
            {"kind":"recipe","group":"apps","id":"steam-gaming","name":"Steam","mark":"game","summary":"Games.","gpu":"required",
             "sizes":[{"id":"recipe","name":"Recipe size","vcpus":8,"memory_gib":16,"disk_gib":200}],"available":false,"unavailable_because":"No GPU is free right now."}])");
        server.answer(server.find("/v1/capacity"),200,R"([{"region":"eu-west","gpus":[{"model":"RTX 3090","available":1,"price_per_hour":"0.40"}]}])");
        QTRY_COMPARE(s.deployables().size(),3);
        // Apps first, in Core's order; the unavailable tile is listed, dimmed.
        QCOMPARE(s.deployables()[0].toMap()["id"].toString(),QString("ollama-openwebui"));
        QCOMPARE(s.deployables()[1].toMap()["id"].toString(),QString("steam-gaming"));
        // A Repeater's tiles have a visual parent and no QObject one, so they
        // are found through the item tree, not findChild.
        std::function<QQuickItem*(QQuickItem*)> find=[&](QQuickItem* item) -> QQuickItem* {
            if (!item) return nullptr;
            if (item->objectName()=="tile-steam-gaming") return item;
            for (auto child:item->childItems()) if (auto hit=find(child)) return hit;
            return nullptr;
        };
        QQuickItem* gaming=nullptr;
        QTRY_VERIFY((gaming=find(popup->property("contentItem").value<QQuickItem*>()))!=nullptr);
        QTRY_VERIFY(gaming->isVisible()); QVERIFY(gaming->opacity()<1);
        QVERIFY(QMetaObject::invokeMethod(popup,"pick",Q_ARG(QVariant,s.deployables()[1])));
        QVERIFY(popup->property("chosen").isNull() || !popup->property("chosen").toMap().contains("id"));
        QTest::qWait(100);
        auto first=view.grabWindow(); QVERIFY(!first.isNull());
        QVERIFY(first.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+"/deploy-step1.png"));

        QVERIFY(QMetaObject::invokeMethod(popup,"choose",Q_ARG(QVariant,s.deployables()[2])));
        QTRY_COMPARE(popup->property("step").toInt(),2);
        auto name=object->findChild<QObject*>("deployName"); QVERIFY(name);
        QCOMPARE(name->property("text").toString(),QString("ubuntu-1"));
        // The web's estimate, word for word: Core's price for the size.
        auto estimate=object->findChild<QObject*>("deployEstimate"); QVERIFY(estimate);
        // The design's [×]: Esc is not the only way out (the parity sheet).
        auto closer=object->findChild<QObject*>("deployClose"); QVERIFY(closer);
        QCOMPARE(estimate->property("text").toString(),QString("Estimate €0.0300/h · nothing is charged in closed testing."));
        QVERIFY(name->setProperty("text",QStringLiteral("-notes")));
        auto confirm=object->findChild<QObject*>("deployConfirm"); QVERIFY(confirm);
        QTRY_VERIFY(!confirm->property("enabled").toBool());
        auto hint=object->findChild<QObject*>("deployNameHint"); QVERIFY(hint);
        QCOMPARE(hint->property("text").toString(),QString("name cannot start or end with a hyphen"));
        QVERIFY(name->setProperty("text",QStringLiteral("notes")));
        QTRY_VERIFY(confirm->property("enabled").toBool());
        QTest::qWait(100);
        auto second=view.grabWindow(); QVERIFY(!second.isNull());
        QVERIFY(second.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+"/deploy-step2.png"));

        QVERIFY(QMetaObject::invokeMethod(popup,"deploy"));
        const QByteArray path="/v1/deploy?project=a";
        QTRY_VERIFY(server.find(path)>=0);
        const auto post=server.find(path); QCOMPARE(server.calls[post].method,QByteArray("POST"));
        const auto key=server.header(post,"Idempotency-Key"); QVERIFY2(key.size()>=32,key.constData());
        const auto body=QJsonDocument::fromJson(server.calls[post].body).object();
        QCOMPARE(body["item"].toObject()["kind"].toString(),QString("image"));
        QCOMPARE(body["item"].toObject()["id"].toString(),QString("ubuntu-26.04"));
        QCOMPARE(body["name"].toString(),QString("notes")); QCOMPARE(body["count"].toInt(),1);
        QCOMPARE(body["size"].toString(),QString("small")); QVERIFY(!body.contains("gpu")); QVERIFY(!body.contains("olderCore"));
        server.answer(post,400,R"({"error":"name may use letters, digits and hyphens only","code":"name_invalid","field":"name"})");
        QTRY_COMPARE(hint->property("text").toString(),QString("name may use letters, digits and hyphens only"));
        QVERIFY(popup->property("visible").toBool());

        // The retry is the same attempt: the same key.
        QSignalSpy made(&s,&OmnuvSession::deployed);
        QVERIFY(QMetaObject::invokeMethod(popup,"deploy"));
        QTRY_VERIFY(server.find(path,post+1)>=0);
        const auto again=server.find(path,post+1);
        QCOMPARE(server.header(again,"Idempotency-Key"),key);
        server.answer(again,201,R"({"instances":[{"id":"i-9","name":"notes","console_password":"vK7q-ma2T-9xfP"}]})");
        QTRY_COMPARE(made.size(),1);
        QCOMPARE(made[0][0].toList()[0].toMap()["console_password"].toString(),QString("vK7q-ma2T-9xfP"));
        QTRY_VERIFY(!popup->property("visible").toBool());
        // A new deploy is a new attempt: a new key.
        QVERIFY(QMetaObject::invokeMethod(popup,"open")); QTRY_VERIFY(popup->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(popup,"choose",Q_ARG(QVariant,s.deployables()[2])));
        QVERIFY(popup->property("key").toString().toLatin1()!=key);
    }

    // Console ↗ (the Instances redesign): the console's own page for one
    // instance, by its id, from Core's `console_url`; nothing from an older
    // Core, and nothing from an address that is not https.
    void consoleLinkIsTheConsolesOwnPageById() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        QCOMPARE(s.consoleLinkFor("i-1"),QString());
        s.m_consoleUrl="https://console.omnuv.example";
        QCOMPARE(s.consoleLinkFor("6c1e0a4b-1f2e-4d3c-9b8a-7f6e5d4c3b2a"),
                 QString("https://console.omnuv.example/compute/instances?focus=6c1e0a4b-1f2e-4d3c-9b8a-7f6e5d4c3b2a&panel=console"));
        QCOMPARE(s.consoleLinkFor(""),QString());
        // Read from /v1/me, the latest answer; and an http one off this
        // machine is refused, whatever was known before.
        auto last=[&]() { int at=-1; for (int i=0;i<server.calls.size();++i) if (server.calls[i].path=="/v1/me") at=i; return at; };
        s.m_consoleUrl.clear();
        s.m_identityPending=false; s.fetchIdentity();
        QTRY_VERIFY(server.count("/v1/me")>=2);
        auto me=QJsonDocument::fromJson(identity()).object(); me["console_url"]="https://console.omnuv.example/";
        server.answer(last(),200,QJsonDocument(me).toJson());
        QTRY_COMPARE(s.consoleUrl(),QString("https://console.omnuv.example"));
        const int asked=server.count("/v1/me");
        s.m_identityPending=false; s.fetchIdentity();
        QTRY_VERIFY(server.count("/v1/me")>asked);
        me["console_url"]="http://console.evil.example/";
        server.answer(last(),200,QJsonDocument(me).toJson());
        QTRY_COMPARE(s.consoleUrl(),QString());
    }

    // `omnuv://open?instance=`, decided: opened on the network; **refused
    // off it** (3, which the handlers answer with the app's Join); refused
    // signed out, unknown, or with no page; and only a uuid is an id.
    void openRefusedOffTheNetwork() {
        using namespace OmnuvLinkCli;
        auto on=openVerdict(true,true,true,"chat","c0a8.p.cloud.omnuv.example",8080,"research");
        QCOMPARE(on.code,int(Opened)); QCOMPARE(on.url,QUrl("http://c0a8.p.cloud.omnuv.example:8080/"));
        auto off=openVerdict(true,true,false,"chat","c0a8.p.cloud.omnuv.example",8080,"research");
        QCOMPARE(off.code,int(OffNetwork)); QVERIFY(off.url.isEmpty());
        QVERIFY2(off.line.contains("not on research's private network"),qPrintable(off.line));
        QCOMPARE(openVerdict(false,true,true,"chat","h",8080,"r").code,int(Refused));
        QCOMPARE(openVerdict(true,false,true,"chat","h",8080,"r").code,int(Refused));
        QCOMPARE(openVerdict(true,true,true,"notes","h",0,"r").code,int(Refused));
        // Core's HTTPS address wins once it is sent (0236), port or not.
        auto secure=openVerdict(true,true,true,"chat","c0a8.p.cloud.omnuv.example",8080,"research","https://c0a8.p.omnuv.example/");
        QCOMPARE(secure.code,int(Opened)); QCOMPARE(secure.url,QUrl("https://c0a8.p.omnuv.example/"));
        QVERIFY(openVerdict(true,true,true,"notes","h",0,"r").url.isEmpty());
        QVERIFY(validInstanceId("6c1e0a4b-1f2e-4d3c-9b8a-7f6e5d4c3b2a"));
        QVERIFY(!validInstanceId("../../etc"));
        QVERIFY(!validInstanceId("6c1e0a4b-1f2e-4d3c-9b8a-7f6e5d4c3b2a\nx"));
        QVERIFY(!validInstanceId("chat"));
    }

    // Core's name rule, in Core's words, before Core is asked; a batch is
    // checked name by name.
    void theNameRuleIsCores() {
        QCOMPARE(OmnuvSession::nameProblem("team-chat"),QString());
        QCOMPARE(OmnuvSession::nameProblem(QString(48,'x')),QString());
        QCOMPARE(OmnuvSession::nameProblem(""),QString("name must be 1-48 characters"));
        QCOMPARE(OmnuvSession::nameProblem(QString(49,'x')),QString("name must be 1-48 characters"));
        QVERIFY(OmnuvSession::nameProblem("team chat").contains("letters, digits and hyphens only"));
        QVERIFY(OmnuvSession::nameProblem("café").contains("letters, digits and hyphens only"));
        QCOMPARE(OmnuvSession::nameProblem("chat-"),QString("name cannot start or end with a hyphen"));
        QCOMPARE(OmnuvSession::nameProblem(QString(47,'x'),1),QString());
        QVERIFY(OmnuvSession::nameProblem(QString(47,'x'),2).endsWith("-1: name must be 1-48 characters"));
    }

    // **A model and its cards, said as the web says them** (llm.ts), from
    // Core's `/v1/llm/options` as production answered it on 14 October 2026
    // (qwen3.8-27b-fp8, all three cards free), plus a layout across providers
    // that is greyed out by its gate. Offered first, fewer cards first; one
    // machine of alike cards asks `gpu`, anything else `llm_layout`, with
    // `spread` only across providers; a split is several machines.
    void aModelsLayoutsAreSaidAndAskedAsTheWebDoes() {
        const QByteArray answer = R"({"model_set":"2026-10-c","models":[{"id":"qwen3.8-27b-fp8","display_name":"Qwen 3.8 27B","weights_gb":30.9,"layouts":[
            {"cards":["RTX 3090"],"machines":1,"providers":1,"fits":false,"offered":false,"why_not":{"code":"weights_too_large","needed_mib":32087,"usable_mib":23347},"max_context":0},
            {"cards":["RTX 3090","RTX 3090"],"machines":1,"providers":1,"fits":true,"offered":true,"why_not":null,"max_context":102442},
            {"cards":["RTX 3090","RTX 3090"],"machines":2,"providers":1,"fits":true,"offered":true,"why_not":null,"max_context":32431},
            {"cards":["RTX 3090","RTX 4090"],"machines":2,"providers":2,"fits":true,"offered":true,"why_not":null,"max_context":32298,"opt_in":"cross_provider"},
            {"cards":["RTX 4090","RTX 4090"],"machines":2,"providers":2,"fits":true,"offered":false,"why_not":{"code":"cross_provider_not_open"},"max_context":32298}]},
            {"id":"none","display_name":"Nothing","weights_gb":1,"layouts":[{"cards":["RTX 3090"],"machines":1,"providers":1,"fits":true,"offered":false,"why_not":{"code":"no_free_card"},"max_context":4000}]}]})";
        const auto models = OmnuvSession::shapeLlmOptions(answer);
        QCOMPARE(models.size(), 2);
        const auto m = models[0].toMap();
        QCOMPARE(m.value("id").toString(), QString("qwen3.8-27b-fp8"));
        QVERIFY(!m.value("none_offered").toBool());
        QVERIFY(models[1].toMap().value("none_offered").toBool());
        const auto ls = m.value("layouts").toList();
        QStringList keys, labels, words;
        for (const auto& v : ls) {
            keys << v.toMap().value("key").toString();
            labels << v.toMap().value("label").toString();
            words << v.toMap().value("words").toString();
        }
        QCOMPARE(keys, QStringList({"RTX 3090+RTX 3090/1/1", "RTX 3090+RTX 3090/2/1", "RTX 3090+RTX 4090/2/2",
                                    "RTX 4090+RTX 4090/2/2", "RTX 3090/1/1"}));
        QCOMPARE(labels, QStringList({"2 × RTX 3090 in one machine", "2 × RTX 3090 in 2 machines",
                                      "RTX 3090 + RTX 4090 on two providers", "2 × RTX 4090 on two providers", "1 × RTX 3090"}));
        QCOMPARE(words[0], QString("about 102,000 tokens of context"));
        QCOMPARE(words[1], QString("about 32,000 tokens of context"));
        QCOMPARE(words[2], QString("about 32,000 tokens of context · split across providers, which you are asked to agree to"));
        QVERIFY(words[3].startsWith("Fits, and is not offered here yet: these cards are on different providers"));
        QCOMPARE(words[4], QString("Does not fit: it needs 31.3 GiB on each card, and a card offers 22.8 GiB."));

        const auto one = ls[0].toMap(), pair = ls[1].toMap(), across = ls[2].toMap(), shut = ls[3].toMap();
        QCOMPARE(one.value("request").toMap().value("gpu").toMap(), QVariantMap({{"model", "RTX 3090"}, {"count", 2}}));
        QVERIFY(!one.value("split").toBool());
        QVERIFY(pair.value("split").toBool() && !pair.value("opt_in").toBool());
        QCOMPARE(pair.value("request").toMap().value("llm_layout").toMap().value("machines").toInt(), 2);
        QVERIFY(!pair.value("request").toMap().contains("spread"));
        QVERIFY(across.value("opt_in").toBool() && across.value("choosable").toBool());
        QCOMPARE(across.value("request").toMap().value("spread").toString(), QString("allow"));
        QVERIFY(!shut.value("choosable").toBool());
        // An older Core says no opt_in: across providers still asks for one.
        QVERIFY(shut.value("opt_in").toBool());
        QVERIFY(OmnuvSession::crossProviderWords().startsWith("This splits the model across two providers."));
    }

    // The card's word and its app, as Core sends them (section 7): `app`'s
    // word, its step and its deployment; Core's mark over the image's guess;
    // Ready is as usable as Running, and Installing is under way, not a fault.
    // **A machine is named by id, by Core's names, and by a bare name only
    // with every live namesake returned** (the assets-by-id audit, 3 October
    // 2026): pairing matched a row by host *or* name and took the first, and
    // the command-line stream path let upstream match a saved host by name.
    void aMachineIsFoundByIdAndANameIsNeverResolvedToTheFirst() {
        const QString a="6f1c2d4e-0000-4000-8000-00000000000a", b="6f1c2d4e-0000-4000-8000-00000000000b",
                      c="6f1c2d4e-0000-4000-8000-00000000000c", proj="7a1b2c3d-4e5f-4a6b-8c7d-000000000002";
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id",a},{"name","rig"},{"status","Deleting"},{"private_name","rig-7a1b2c3d.internal"},
                        {"private_host",a+"."+proj+".cloud.omnuv.com"}},
            QJsonObject{{"id",b},{"name","rig"},{"status","Running"},{"private_name","rig-7a1b2c3d.internal"},
                        {"private_host",b+"."+proj+".cloud.omnuv.com"}},
            QJsonObject{{"id",c},{"name","chat"},{"status","Running"},{"private_name","chat-7a1b2c3d.internal"}}});
        QCOMPARE(m.rowsFor(a), QList<int>{0});                                   // an id finds even the one going
        QCOMPARE(m.rowsFor(b.toUpper()), QList<int>{1});
        QCOMPARE(m.rowsFor(a+"."+proj+".cloud.omnuv.com"), QList<int>{0});        // Core's name by id
        // D-1: a name by id saved under another domain finds its machine by
        // the id it carries, and is given the machine's current host.
        QCOMPARE(m.rowsFor(b+"."+proj+".omnuv.net"), QList<int>{1});
        QCOMPARE(m.rowsFor(b.toUpper()+"."+proj+".OMNUV.NET."), QList<int>{1});
        QCOMPARE(m.hostAt(m.rowsFor(b+"."+proj+".omnuv.net").value(0, -1)), b+"."+proj+".cloud.omnuv.com");
        // The nearest things it must ignore: an unknown id in a name by id, a
        // first label that is not a whole id, no project id, no domain.
        QVERIFY(m.rowsFor("6f1c2d4e-0000-4000-8000-0000000000ff."+proj+".omnuv.net").isEmpty());
        QCOMPARE(m.rowsFor("rig."+proj+".omnuv.net"), QList<int>{1});            // a bare name, as before
        QVERIFY(m.rowsFor(b.left(8)+"."+proj+".omnuv.net").isEmpty());
        QVERIFY(m.rowsFor(b+".rig.omnuv.net").isEmpty());
        QVERIFY(m.rowsFor(b+"."+proj).isEmpty());
        QCOMPARE(m.rowsFor("rig-7a1b2c3d.internal"), QList<int>{1});              // the older name: live rows only
        QCOMPARE(m.rowsFor("rig"), QList<int>{1});                                 // the deleting namesake excluded
        QCOMPARE(m.rowsFor("chat-7a1b2c3d.internal"), QList<int>{2});
        QVERIFY(m.rowsFor("6f1c2d4e-0000-4000-8000-0000000000ff").isEmpty());     // an unknown id is not a name
        QVERIFY(m.rowsFor("ghost").isEmpty());
        m.replace(QJsonArray{
            QJsonObject{{"id",a},{"name","rig"},{"status","Running"}},
            QJsonObject{{"id",b},{"name","rig"},{"status","Stopped"}}});
        QCOMPARE(m.rowsFor("rig"), (QList<int>{0,1}));                             // both, for the caller to refuse
        QVERIFY(MachineModel::isInstanceId(a) && !MachineModel::isInstanceId("rig") && !MachineModel::isInstanceId(a.left(8)));
    }

    // ssh to a host the list does not hold is refused: its key would be
    // remembered by the name, which the next machine made under it inherits.
    void sshIsRefusedWithoutTheMachinesId() {
        const QString a="6f1c2d4e-0000-4000-8000-00000000000a";
        MachineModel m;
        m.replace(QJsonArray{QJsonObject{{"id",a},{"name","rig"},{"status","Running"},{"private_name","rig-7a1b2c3d.internal"}}});
        QCOMPARE(OmnuvSession::hostKeyAlias(&m, "rig-7a1b2c3d.internal"), QString("-oHostKeyAlias=omnuv-%1").arg(a));
        QCOMPARE(OmnuvSession::hostKeyAlias(&m, "ghost-7a1b2c3d.internal"), QString());   // not in the list: no ssh
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        QVERIFY(!s.openTerminal("ghost-7a1b2c3d.internal", "ubuntu"));
    }

    void theModelReadsCoresWordAndApp() {
        MachineModel m;
        m.replace(QJsonArray{
            QJsonObject{{"id","i-1"},{"name","chat"},{"status","Installing"},{"mark","chat"},{"access","web"},{"image","ubuntu-26.04-ollama"},
                        {"private_name","chat-a.internal"},{"vcpus",4},{"memory_mib",8192},{"disk_gib",60},{"price_per_hour","0.42"},
                        {"app",QJsonObject{{"deployment_id","d-1"},{"recipe_id","ollama-openwebui"},{"name","Ollama + Open WebUI"},{"status","Installing"},
                                            {"step",QJsonObject{{"n",2},{"of",3},{"label","Starting the application"}}},{"typical_secs",190},
                                            {"loses","its chats"}}}},
            QJsonObject{{"id","i-2"},{"name","site"},{"status","Ready"},{"private_name","site-a.internal"},{"image","ubuntu-26.04"}}});
        const auto roles=m.roleNames();
        auto at=[&](int row,const char* role) { return m.data(m.index(row),roles.key(role,-1)); };
        QCOMPARE(at(0,"status").toString(),QString("Installing"));
        QCOMPARE(at(0,"workload").toString(),QString("chat"));
        QCOMPARE(at(0,"access").toString(),QString("web"));
        QCOMPARE(at(0,"hasApp").toBool(),true);
        QCOMPARE(at(0,"stepN").toInt(),2); QCOMPARE(at(0,"stepOf").toInt(),3);
        QCOMPARE(at(0,"stepLabel").toString(),QString("Starting the application"));
        QCOMPARE(at(0,"typicalSecs").toInt(),190); QCOMPARE(at(0,"memoryGib").toInt(),8);
        QCOMPARE(at(0,"ready").toBool(),false);
        QCOMPARE(m.deploymentIdAt(0),QString("d-1"));
        QCOMPARE(m.deploymentIdAt(1),QString());
        QCOMPARE(at(1,"ready").toBool(),true);
        QCOMPARE(m.healthAt(0),Machine::Health::Moving);
        QCOMPARE(m.healthAt(1),Machine::Health::Good);
        // "<name> is ready" on the word becoming usable, once.
        QSignalSpy ready(&m,&MachineModel::machineBecameReady);
        auto running=QJsonArray{QJsonObject{{"id","i-1"},{"name","chat"},{"status","Running"}},
                                QJsonObject{{"id","i-2"},{"name","site"},{"status","Ready"}}};
        m.replace(running);
        QCOMPARE(ready.size(),1); QCOMPARE(ready[0][0].toString(),QString("chat"));
        m.replace(running); QCOMPARE(ready.size(),1);
    }

    // Pairing claims the stream login of the row's own deployment
    // (`app.deployment_id`), and never reads the list of deployments for it.
    void pairingUsesTheRowsDeployment() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_machines->replace(QJsonArray{QJsonObject{{"id","i-1"},{"name","rig"},{"status","Running"},{"private_name","rig-a.internal"},
            {"stream_app","Desktop"},{"app",QJsonObject{{"deployment_id","d-7"},{"name","Steam"},{"status","Running"}}}}});
        const auto target=s.connectionTarget(0); QVERIFY(!target.isEmpty());
        s.deliverPin(target,"1234");
        QTRY_VERIFY(server.find("/v1/deployments/d-7/stream-credentials/claim?project=a")>=0
                    || server.find("/v1/deployments/d-7/stream-credentials/claim")>=0);
        QCOMPARE(server.count("/v1/deployments?project=a"),0);
        s.finishPairing();
    }

    // The macOS identity moved from Moonlight's domain to Omnuv's (25
    // September 2026): a person's settings (paired machines, the saved
    // deployment) come along once; a second start, or a person who already
    // has Omnuv settings, changes nothing; the old copy is kept.
    void settingsMoveOnceToTheNewIdentity() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QSettings old(dir.filePath("old.ini"), QSettings::IniFormat), now(dir.filePath("new.ini"), QSettings::IniFormat);
        old.setValue("omnuv/coreUrl","https://api.omnuv.com");
        old.setValue("hosts/1/hostname","gamerig"); old.setValue("hosts/size",1);
        old.sync();
        QVERIFY(omnuvMoveSettingsOnce(old, now));
        QCOMPARE(now.value("omnuv/coreUrl").toString(),QString("https://api.omnuv.com"));
        QCOMPARE(now.value("hosts/1/hostname").toString(),QString("gamerig"));
        QCOMPARE(now.value("omnuv/settingsMovedFrom").toString(),old.fileName());
        QCOMPARE(old.value("omnuv/coreUrl").toString(),QString("https://api.omnuv.com"));
        // Once: a later change on the old side is not copied over the new.
        old.setValue("omnuv/coreUrl","https://api.test.omnuv.com"); old.sync();
        QVERIFY(!omnuvMoveSettingsOnce(old, now));
        QCOMPARE(now.value("omnuv/coreUrl").toString(),QString("https://api.omnuv.com"));
        // Fallbacks do not count as settings (macOS reads the global domain
        // into every QSettings, so a brand-new one never looked empty: the
        // move was skipped on 9101). The same shape on any platform: an
        // organization-wide file that the application's settings fall back to.
        {
            QTemporaryDir scoped; QVERIFY(scoped.isValid());
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, scoped.path());
            QSettings orgWide(QSettings::IniFormat, QSettings::UserScope, "OmnuvTest");
            orgWide.setValue("global/locale", "en_GB"); orgWide.sync();
            QSettings upstream(QSettings::IniFormat, QSettings::UserScope, "OldOrg", "OmnuvClient");
            upstream.setValue("omnuv/coreUrl", "https://api.omnuv.com"); upstream.sync();
            QSettings target(QSettings::IniFormat, QSettings::UserScope, "OmnuvTest", "OmnuvClient");
            QVERIFY(!target.allKeys().isEmpty());   // what the check used to see
            QVERIFY(omnuvMoveSettingsOnce(upstream, target));
            QCOMPARE(target.value("omnuv/coreUrl").toString(), QString("https://api.omnuv.com"));
        }
        // Nothing to move, nothing written.
        QSettings none(dir.filePath("none.ini"), QSettings::IniFormat), fresh(dir.filePath("fresh.ini"), QSettings::IniFormat);
        QVERIFY(!omnuvMoveSettingsOnce(none, fresh));
        QVERIFY(fresh.allKeys().isEmpty());
    }

    // omnuv:// read by the client itself (5 October 2026), the cases the
    // scripts' handle_test held them to: what each link becomes, and each
    // refusal in its words.
    void aLinkIsTheClientsOwnArgumentsOrIsRefused() {
        const QString id("6f1d2c3b-4a59-4e8f-9a0b-1c2d3e4f5a6b");
        auto args=[](const QString& url){ const auto l=omnuvParseDeepLink(url); return l.kind==OmnuvDeepLink::Arguments ? l.arguments.join('|') : QString("refused: ")+l.why; };
        QCOMPARE(args("omnuv://stream?instance="+id), QString("stream-instance|")+id);
        QCOMPARE(args("omnuv://open?instance="+id), QString("open-instance|")+id);
        QCOMPARE(args("omnuv://open/?instance="+id), QString("open-instance|")+id);
        QCOMPARE(args("OMNUV://Open?instance="+id), QString("open-instance|")+id);
        QCOMPARE(args("omnuv://stream?host=gpu-1-ab12cd34.internal&app=Desktop"), QString("stream|gpu-1-ab12cd34.internal|Desktop"));
        QCOMPARE(args("omnuv://stream?host=rig.internal"), QString("stream|rig.internal"));
        QCOMPARE(args("omnuv://stream?host=rig.internal&app=Steam%20Big%20Picture"), QString("stream|rig.internal|Steam Big Picture"));
        QCOMPARE(args("omnuv://stream?host=rig.internal&app=Steam+Big+Picture"), QString("stream|rig.internal|Steam Big Picture"));
        const auto ssh=omnuvParseDeepLink("omnuv://ssh?instance="+id+"&host=web-1.internal&user=omnuv");
        QCOMPARE(int(ssh.kind),int(OmnuvDeepLink::Ssh));
        QCOMPARE(ssh.host+"|"+ssh.user+"|"+ssh.instance, QString("web-1.internal|omnuv|")+id);
        QCOMPARE(int(omnuvParseDeepLink("omnuv://join").kind),int(OmnuvDeepLink::Enrol));
        const QList<QPair<QString,QString>> refusals{
            {"omnuv://ssh?host=web-1.internal&user=omnuv","names no instance"},
            {"omnuv://ssh?instance="+id+"-x&host=web-1.internal","will not open"},
            {"omnuv://ssh?instance="+id+"&host=-oProxyCommand=calc","will not open"},
            {"omnuv://ssh?instance="+id+"&host=x%26calc","will not open"},
            {"omnuv://ssh?instance="+id+"&host=web.internal&user=-oProxy","will not open"},
            {"omnuv://stream?host=rig.internal&app=-x","will not open"},
            {"omnuv://stream?host=rig.internal&app=a%22b","will not open"},
            {"omnuv://stream","no machine"},
            {"omnuv://join?key=ABCDEF","no longer carry"},
            {"omnuv://open?instance=../../etc","will not open"},
            {"omnuv://stream?instance=-oProxy","will not open"},
            {"omnuv://open","no instance"},
            {"omnuv://wipe?host=x","unknown link"},
            {"https://evil.example/omnuv://open","not an omnuv link"}};
        for (const auto& r : refusals) {
            const auto l=omnuvParseDeepLink(r.first);
            QVERIFY2(l.kind==OmnuvDeepLink::Refused && l.why.contains(r.second), qPrintable(r.first+" -> "+l.why));
        }
        QVERIFY(omnuvIsDeepLink("omnuv://open") && omnuvIsDeepLink("Omnuv:x") && !omnuvIsDeepLink("stream"));
    }

    // 5 October 2026: Core's web_url reaches the model only as https.
    void aMachinesWebUrlIsKeptOnlyWhenItIsHttps() {
        MachineModel m;
        const auto rows = QJsonArray{
            QJsonObject{{"id","11111111-1111-4111-8111-111111111111"},{"name","chat"},{"status","Running"},{"web_port",8080},
                        {"private_name","chat-1.internal"},{"web_url","https://a.p.omnuv.net/"}},
            QJsonObject{{"id","22222222-2222-4222-8222-222222222222"},{"name","plain"},{"status","Running"},{"web_port",8080},
                        {"private_name","plain-1.internal"},{"web_url","http://b.p.omnuv.net:8080/"}}};
        m.replace(rows);
        QCOMPARE(m.webUrlAt(0), QString("https://a.p.omnuv.net/"));
        QCOMPARE(m.webUrlAt(1), QString());
    }

    // 5 October 2026: a fresh profile streams with no quality mark, and a
    // saved choice, either way, is never overwritten by the first run.
    void aFirstRunTurnsQualityWarningsOffAndKeepsAChoice() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        QSettings().clear();
        omnuvApplyFirstRunResolution();
        QVERIFY(QSettings().contains("connwarnings"));
        QCOMPARE(QSettings().value("connwarnings").toBool(), false);
        QSettings().setValue("connwarnings", true);
        omnuvApplyFirstRunResolution();
        QCOMPARE(QSettings().value("connwarnings").toBool(), true);
    }

    // Nothing named, the session is on production; OMNUV_CORE_URL beats it,
    // a saved choice beats both, and an emptied address goes back to it. A
    // real session, not a fixture, on settings of its own.
    void productionIsTheAddressNobodyHasToType() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        const auto fixture = qgetenv("OMNUV_FIXTURE_URL"), env = qgetenv("OMNUV_CORE_URL");
        qunsetenv("OMNUV_FIXTURE_URL"); qunsetenv("OMNUV_CORE_URL");
        QSettings().remove("omnuv/coreUrl");
        const QString production("https://api.omnuv.com");
        {
            OmnuvSession s;
            QCOMPARE(s.coreUrl(), production);
            QCOMPARE(s.productionCoreUrl(), production);
        }
        qputenv("OMNUV_CORE_URL", "https://env.example.test");
        {
            OmnuvSession s;
            QCOMPARE(s.coreUrl(), QString("https://env.example.test"));
        }
        QSettings().setValue("omnuv/coreUrl", "https://saved.example.test");
        {
            OmnuvSession s;
            QCOMPARE(s.coreUrl(), QString("https://saved.example.test"));
            s.setCoreUrl("  ");
            QCOMPARE(s.coreUrl(), production);
        }
        QCOMPARE(QSettings().value("omnuv/coreUrl").toString(), production);
        qunsetenv("OMNUV_CORE_URL");
        if (!env.isEmpty()) qputenv("OMNUV_CORE_URL", env);
        if (!fixture.isEmpty()) qputenv("OMNUV_FIXTURE_URL", fixture);
    }

    // B10: an address named for one run beats the saved one, and is never
    // saved over it. A real session, not a fixture, on settings of its own.
    void theCoreUrlFlagBeatsTheSavedAddressAndIsNotSaved() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        const auto fixture = qgetenv("OMNUV_FIXTURE_URL");
        qunsetenv("OMNUV_FIXTURE_URL");
        QSettings().setValue("omnuv/coreUrl", "https://saved.example.test");
        OmnuvSession::setCoreUrlOverride("https://flag.example.test/");
        {
            OmnuvSession s;
            QCOMPARE(s.coreUrl(), QString("https://flag.example.test"));
        }
        OmnuvSession::setCoreUrlOverride(QString());
        QCOMPARE(QSettings().value("omnuv/coreUrl").toString(), QString("https://saved.example.test"));
        {
            OmnuvSession s;
            QCOMPARE(s.coreUrl(), QString("https://saved.example.test"));
        }
        if (!fixture.isEmpty()) qputenv("OMNUV_FIXTURE_URL", fixture);
    }

    // The router port (4 October 2026): asked of the service, off until the
    // owner says yes, and not offered by a service that cannot be asked.
    void theRouterPortSwitchAsksTheServiceAndSaysWhatTheRouterDid() {
        OmnuvTunnel tunnel; QStringList commands;
        QString allowed = "false", state = "disabled";
        tunnel.m_request = [&](const QString& line) {
            commands << line;
            if (line == "portmap-v1")
                return QString(R"J({"allowed":%1,"mapper":"on","state":"%2","gateway":"UPNP (IG2-IP1)","internal_port":51820,"external_port":40123,"since":"2026-10-04T12:00:00Z"})J").arg(allowed, state);
            if (line == "portmap-v1 on") { allowed = "true"; state = "mapped"; return QString("ok"); }
            return QString("err unknown request");
        };
        tunnel.readPortMapping();
        QVERIFY(tunnel.portMappingKnown());
        QVERIFY(!tunnel.portMappingAllowed());
        QVERIFY(tunnel.portMappingState().startsWith("Off"));
        QVERIFY(!commands.contains("portmap-v1 on")); // reading never turns it on
        tunnel.setPortMappingAllowed(true);
        QVERIFY(commands.contains("portmap-v1 on"));
        QVERIFY(tunnel.portMappingAllowed());
        QVERIFY(tunnel.portMappingState().contains("40123"));
        QVERIFY(OmnuvTunnel::describePortMapping(QJsonObject{{"allowed", true}, {"mapper", "on"}, {"state", "none"},
            {"reason", "discover gateway: no NAT found"}}).startsWith("No router answered"));
        // A refusal is said, and the switch shows the service's answer.
        tunnel.m_request = [](const QString& line) {
            return line == "portmap-v1" ? QString(R"({"allowed":false,"mapper":"","state":"stopped"})")
                                        : QString("err join this device to a network first");
        };
        tunnel.setPortMappingAllowed(true);
        QVERIFY(!tunnel.portMappingAllowed());
        QVERIFY(tunnel.operationError().contains("join this device"));
        // An older service: no switch.
        tunnel.m_request = [](const QString&) { return QString("err unknown request: portmap-v1"); };
        tunnel.readPortMapping();
        QVERIFY(!tunnel.portMappingKnown());
    }

    // The sheet's seventh row, rendered on its own (the sheet needs the
    // stream preferences; this row needs only the tunnel): the switch shows
    // the service's answer, a click asks the service, and a refused click
    // springs back. The picture is for a person to look at.
    void theRouterPortRowShowsTheServicesAnswer() {
        OmnuvTunnel tunnel; QStringList commands; bool refuse = false; QString allowed = "false", state = "disabled";
        tunnel.m_request = [&](const QString& line) {
            commands << line;
            if (line == "portmap-v1")
                return QString(R"J({"allowed":%1,"mapper":"on","state":"%2","external_port":40123})J").arg(allowed, state);
            if (line == "portmap-v1 on") {
                if (refuse) return QString("err join this device to a network first");
                allowed = "true"; state = "mapped"; return QString("ok");
            }
            if (line == "portmap-v1 off") { allowed = "false"; state = "disabled"; return QString("ok"); }
            return QString("err unknown request");
        };
        tunnel.readPortMapping();
        QFile source("/src/app/omnuv/StreamSettingsSheet.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text = QString::fromUtf8(source.readAll());
        const auto begin = text.indexOf("        RowLayout {", text.indexOf("// ---- 7 · Direct connection"));
        const auto end = text.indexOf("        // ---- The other nine hundred lines");
        QVERIFY(begin >= 0 && end > begin);
        auto row = text.mid(begin, end - begin).replace("Omnuv.tunnel.", "tunnel.")
            .replace("Theme.textFamily", "\"sans-serif\"").replace("Theme.bodySize", "14")
            .replace("Theme.captionSize", "12").replace("Theme.strongWeight", "Font.DemiBold")
            .replace("Theme.spacing", "8");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQuickView view;
        view.engine()->rootContext()->setContextProperty("tunnel", &tunnel); QQmlComponent component(view.engine());
        component.setData(("import QtQuick\nimport QtQuick.Controls\nimport QtQuick.Layouts\nRectangle { width: 460; height: 170; color: \"white\"\nColumnLayout { x: 16; y: 8; width: 428\n"
                           + row + "\n}\n}").toUtf8(), QUrl("qrc:/omnuv/PortRowTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(), 2000); QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        auto object = component.create(); QVERIFY2(object, qPrintable(component.errorString()));
        view.setContent(QUrl("qrc:/omnuv/PortRowTest.qml"), &component, object); view.show();
        auto toggle = object->findChild<QObject*>("portMapping"); QVERIFY(toggle);
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        // A person's click, not a call: a click is what could break the binding.
        auto click = [&]() {
            auto item = qobject_cast<QQuickItem*>(toggle);
            const auto centre = item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
            QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, centre);
        };
        QVERIFY(!toggle->property("checked").toBool());
        click();
        QVERIFY(commands.contains("portmap-v1 on"));
        QTRY_VERIFY(toggle->property("checked").toBool());
        QTest::qWait(50);
        auto shot = view.grabWindow(); QVERIFY(!shot.isNull());
        QVERIFY(shot.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR", QDir::tempPath()) + "/router-port-on.png"));
        // Off, then a refused on: the switch stays where the service says.
        click();
        QTRY_VERIFY(!toggle->property("checked").toBool());
        refuse = true;
        click();
        QTRY_VERIFY(!toggle->property("checked").toBool());
        shot = view.grabWindow(); QVERIFY(shot.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR", QDir::tempPath()) + "/router-port-off.png"));
    }

    // 1227: a setup key goes only to the installed service. Root always;
    // this same user only on a development socket; nobody the kernel would
    // not name.
    void theTunnelSocketMustBeServedByTheService() {
        QVERIFY(OmnuvTunnel::trustedPeerUid(0, 1000, false));
        QVERIFY(!OmnuvTunnel::trustedPeerUid(1001, 1000, false));
        QVERIFY(!OmnuvTunnel::trustedPeerUid(1000, 1000, false));
        QVERIFY(OmnuvTunnel::trustedPeerUid(1000, 1000, true));
        QVERIFY(!OmnuvTunnel::trustedPeerUid(1001, 1000, true));
        QVERIFY(!OmnuvTunnel::trustedPeerUid(-1, 1000, true));
    }

    // The same check through the kernel: a daemon on a development socket,
    // run by this same user, is asked and answers. The refusal half needs a
    // peer of another uid, which this process cannot be; it is the pure test
    // above.
    void aDevelopmentDaemonOfThisUserIsTrustedThroughTheKernel() {
        // On a thread of its own and in plain POSIX: request() blocks the
        // thread it runs on, so a server needing this thread's event loop
        // would never answer. It answers every connection until shut down.
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QByteArray path = (dir.path() + "/onv-tunnel.sock").toUtf8();
        const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0); QVERIFY(listener >= 0);
        sockaddr_un addr{}; addr.sun_family = AF_UNIX;
        qstrncpy(addr.sun_path, path.constData(), sizeof(addr.sun_path));
        QVERIFY(::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        QVERIFY(::listen(listener, 8) == 0);
        std::thread daemon([listener]() {
            for (;;) {
                const int peer = ::accept(listener, nullptr, nullptr);
                if (peer < 0) return;
                char line[512]; (void)::read(peer, line, sizeof(line));
                const char reply[] = "state 0 - - fixture\n";
                // MSG_NOSIGNAL: a client that hangs up must fail the assertion
                // below, not kill the test with SIGPIPE.
                (void)::send(peer, reply, sizeof(reply) - 1, MSG_NOSIGNAL);
                ::close(peer);
            }
        });
        const auto before = qgetenv("ONV_TUNNEL_DIR");
        const auto fixture = qgetenv("OMNUV_FIXTURE_URL");
        qputenv("ONV_TUNNEL_DIR", dir.path().toUtf8());
        qunsetenv("OMNUV_FIXTURE_URL");
        QString said;
        {
            OmnuvTunnel tunnel;
            said = tunnel.m_request("state");
        }
        ::shutdown(listener, SHUT_RDWR);
        ::close(listener);
        daemon.join();
        if (before.isEmpty()) qunsetenv("ONV_TUNNEL_DIR"); else qputenv("ONV_TUNNEL_DIR", before);
        if (!fixture.isEmpty()) qputenv("OMNUV_FIXTURE_URL", fixture);
        QVERIFY2(said.startsWith("state"), qPrintable("a daemon of this user on a development socket was refused: " + said));
    }

    // 1271: an answer in two writes is read whole, and one still unfinished
    // at the deadline is no answer. The daemon ends every answer with a
    // newline; the old read took whatever the first readyRead brought.
    void anAnswerIsReadToItsNewlineAndNoFurther() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QByteArray path = (dir.path() + "/onv-tunnel.sock").toUtf8();
        const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0); QVERIFY(listener >= 0);
        sockaddr_un addr{}; addr.sun_family = AF_UNIX;
        qstrncpy(addr.sun_path, path.constData(), sizeof(addr.sun_path));
        QVERIFY(::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        QVERIFY(::listen(listener, 8) == 0);
        std::thread daemon([listener]() {
            // By the line asked, not by the connection's number: the
            // tunnel's constructor asks its own questions first.
            for (;;) {
                const int peer = ::accept(listener, nullptr, nullptr);
                if (peer < 0) return;
                char line[512] = {}; (void)::read(peer, line, sizeof(line) - 1);
                const bool split = qstrncmp(line, "split", 5) == 0, hang = qstrncmp(line, "hang", 4) == 0;
                if (!split && !hang) {
                    const char plain[] = "state 0 - - fixture\n";
                    (void)::send(peer, plain, sizeof(plain) - 1, MSG_NOSIGNAL);
                    ::close(peer); continue;
                }
                const char first[] = "state 0 - - two";
                (void)::send(peer, first, sizeof(first) - 1, MSG_NOSIGNAL);
                // `split` finishes after a pause; `hang` not inside the
                // client's two seconds.
                std::this_thread::sleep_for(std::chrono::milliseconds(split ? 150 : 2600));
                const char rest[] = " writes\nand a second line\n";
                if (split) (void)::send(peer, rest, sizeof(rest) - 1, MSG_NOSIGNAL);
                ::close(peer);
            }
        });
        const auto before = qgetenv("ONV_TUNNEL_DIR");
        const auto fixture = qgetenv("OMNUV_FIXTURE_URL");
        qputenv("ONV_TUNNEL_DIR", dir.path().toUtf8());
        qunsetenv("OMNUV_FIXTURE_URL");
        QString whole, unfinished;
        {
            OmnuvTunnel tunnel;
            whole = tunnel.m_request("split");
            unfinished = tunnel.m_request("hang");
        }
        ::shutdown(listener, SHUT_RDWR);
        ::close(listener);
        daemon.join();
        if (before.isEmpty()) qunsetenv("ONV_TUNNEL_DIR"); else qputenv("ONV_TUNNEL_DIR", before);
        if (!fixture.isEmpty()) qputenv("OMNUV_FIXTURE_URL", fixture);
        QCOMPARE(whole, QStringLiteral("state 0 - - two writes"));
        QVERIFY2(unfinished.isEmpty(), qPrintable("a half answer at the deadline was taken as one: " + unfinished));
    }

    // 1271: the timer's poll does not hold this thread while the daemon is
    // slow; the reading arrives when it answers. `check()` stays synchronous.
    void aSlowDaemonDoesNotHoldTheWindowStill() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QTemporaryDir empty; QVERIFY(empty.isValid());
        const QByteArray path = (dir.path() + "/onv-tunnel.sock").toUtf8();
        const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0); QVERIFY(listener >= 0);
        sockaddr_un addr{}; addr.sun_family = AF_UNIX;
        qstrncpy(addr.sun_path, path.constData(), sizeof(addr.sun_path));
        QVERIFY(::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        QVERIFY(::listen(listener, 8) == 0);
        std::thread daemon([listener]() {
            for (;;) {
                const int peer = ::accept(listener, nullptr, nullptr);
                if (peer < 0) return;
                char line[512] = {}; (void)::read(peer, line, sizeof(line) - 1);
                std::this_thread::sleep_for(std::chrono::milliseconds(700));
                const char reply[] = "state 0 - - fixture\n";
                (void)::send(peer, reply, sizeof(reply) - 1, MSG_NOSIGNAL);
                ::close(peer);
            }
        });
        const auto before = qgetenv("ONV_TUNNEL_DIR");
        const auto fixture = qgetenv("OMNUV_FIXTURE_URL");
        qunsetenv("OMNUV_FIXTURE_URL");
        // Built against nothing, so its constructor's own check is instant.
        qputenv("ONV_TUNNEL_DIR", empty.path().toUtf8());
        qint64 held = -1;
        bool answered = false;
        {
            OmnuvTunnel tunnel;
            QVERIFY(!tunnel.available());
            qputenv("ONV_TUNNEL_DIR", dir.path().toUtf8());
            QElapsedTimer clock; clock.start();
            tunnel.poll();
            held = clock.elapsed();
            // Two requests of 700 ms each, answered off this thread.
            answered = QTest::qWaitFor([&]() { return tunnel.available(); }, 5000);
        }
        ::shutdown(listener, SHUT_RDWR);
        ::close(listener);
        daemon.join();
        if (before.isEmpty()) qunsetenv("ONV_TUNNEL_DIR"); else qputenv("ONV_TUNNEL_DIR", before);
        if (!fixture.isEmpty()) qputenv("OMNUV_FIXTURE_URL", fixture);
        QVERIFY2(held < 300, qPrintable(QString("the poll held the window for %1 ms").arg(held)));
        QVERIFY2(answered, "the poll's reading never arrived");
    }

    // 1271: a daemon that does not answer costs one blocked request per poll,
    // and the polls slow to one in thirty seconds until it answers again.
    void anUnansweringDaemonIsAskedOnceAndLessOften() {
        OmnuvTunnel tunnel;
        QStringList asked;
        bool answering = false;
        tunnel.m_request = [&](const QString& line) {
            asked << line.section(QLatin1Char(' '), 0, 0);
            return answering ? (line.startsWith("membership-v1") ? QStringLiteral("{}") : QStringLiteral("state 0 - - ok")) : QString();
        };
        tunnel.m_timer.setInterval(3000);
        tunnel.check();
        QCOMPARE(asked, QStringList{"membership-v1"});
        QCOMPARE(tunnel.m_timer.interval(), 6000);
        for (int i = 0; i < 5; ++i) tunnel.check();
        QCOMPARE(tunnel.m_timer.interval(), 30000);
        answering = true; asked.clear();
        tunnel.check();
        QCOMPARE(asked, (QStringList{"membership-v1", "state"}));
        QCOMPARE(tunnel.m_timer.interval(), 3000);
    }

    // 1325: a name from Core reaches ssh (and, on Windows, cmd) only when it
    // is a machine's name and a login name.
    void onlyAMachinesNameReachesSsh() {
        QVERIFY(OmnuvSession::sshTargetIsSafe("gpu-1-ab12cd34.internal", "omnuv"));
        QVERIFY(OmnuvSession::sshTargetIsSafe("web.internal", QString()));
        QVERIFY(OmnuvSession::sshTargetIsSafe("10.200.0.4", "ubuntu"));
        for (const char* host : {"-oProxyCommand=calc", "x&calc", "a b", "web|x", "web.internal;id", "", ".web", "web..x"})
            QVERIFY2(!OmnuvSession::sshTargetIsSafe(host, "omnuv"), host);
        for (const char* user : {"-oProxy", "a&b", "root x", "%USERNAME%"})
            QVERIFY2(!OmnuvSession::sshTargetIsSafe("web.internal", user), user);
    }

    // 1319: a management address the daemon would refuse never reaches it:
    // plain http to another machine is refused here, before enrol-v1.
    void aManagementAddressTheDaemonWouldRefuseIsRefusedFirst() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon;
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->join(); QTRY_VERIFY(server.find("/v1/networks?project=a")>=0);
        server.answer(server.find("/v1/networks?project=a"),200,R"([{"id":"network-a"}])");
        QTRY_VERIFY(server.find("/v1/networks/network-a/devices")>=0);
        const auto post=server.find("/v1/networks/network-a/devices");
        server.answer(post,200,QJsonDocument(QJsonObject{{"id",QJsonDocument::fromJson(server.calls[post].body).object().value("attempt_id")},
            {"setup_key","fixture-only"},{"command","OmnuvClient enrol fixture-only"},{"management_url","http://overlay.example.test"}}).toJson());
        QTRY_VERIFY(s.m_tunnel->operationError().contains("usable address"));
        QVERIFY(!daemon.commands.contains("enrol-v1"));
    }

    void explicitMoveDialogRendersTheOriginalMembershipAndCancellation() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_networkMovePrompt="Move to Project B? Revoke device old-device in Project A at https://original.example.test first.";
        QFile source("/src/app/omnuv/OmnuvView.qml"); QVERIFY(source.open(QIODevice::ReadOnly));
        const auto text=QString::fromUtf8(source.readAll());
        const auto begin=text.lastIndexOf("    Dialog {",text.indexOf("id: networkMove"));
        const auto end=text.indexOf("    Dialog {",begin+1); QVERIFY(begin>=0 && end>begin);
        auto dialog=text.mid(begin,end-begin).replace("Omnuv.","sample.");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software); QQuickView view;
        view.engine()->rootContext()->setContextProperty("sample",&s); QQmlComponent component(view.engine());
        component.setData(("import QtQuick\nimport QtQuick.Controls\nRectangle { id: root; width: 900; height: 500; color: \"white\"\n"+dialog+"\n}").toUtf8(),QUrl("qrc:/omnuv/MoveTest.qml"));
        QTRY_VERIFY_WITH_TIMEOUT(!component.isLoading(),2000); QVERIFY2(component.isReady(),qPrintable(component.errorString()));
        auto object=component.create(); QVERIFY2(object,qPrintable(component.errorString()));
        view.setContent(QUrl("qrc:/omnuv/MoveTest.qml"),&component,object); view.show();
        auto popup=object->findChild<QObject*>("networkMove"); QVERIFY(popup); QVERIFY(QMetaObject::invokeMethod(popup,"open"));
        QTRY_VERIFY(popup->property("visible").toBool()); QTest::qWait(100);
        auto shot=view.grabWindow(); QVERIFY(!shot.isNull());
        QVERIFY(shot.save(qEnvironmentVariable("OMNUV_TEST_ARTIFACT_DIR",QDir::tempPath())+"/network-move-confirmation.png"));
        QVERIFY(QMetaObject::invokeMethod(popup,"reject")); QTRY_VERIFY(s.networkMovePrompt().isEmpty());
    }
    void enrollmentJournalIsDurableScopedAndRefusesBrokenStorage() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QJsonObject scope{{"core_url","https://core.example.test"},{"account_id","account-a"},{"project_id","project-a"},{"network_id","network-a"}};
        OmnuvEnrollmentJournal first(false,dir.path()+"/saved.ini"); QJsonObject a,b;
        QVERIFY(first.reserve(scope,&a)); OmnuvEnrollmentJournal reopened(false,dir.path()+"/saved.ini");
        QVERIFY(reopened.reserve(scope,&b)); QCOMPARE(a,b);
        auto other=scope; other["account_id"]="account-b"; QVERIFY(reopened.reserve(other,&b)); QVERIFY(a!=b);
        QFile blocker(dir.path()+"/not-a-directory"); QVERIFY(blocker.open(QIODevice::WriteOnly)); blocker.close();
        OmnuvEnrollmentJournal broken(false,blocker.fileName()+"/settings.ini"); QVERIFY(!broken.reserve(scope,&b));
        QVERIFY2(broken.error().contains("not-a-directory") && broken.error().contains("cannot be created"), qPrintable(broken.error()));
        QFile corrupt(dir.path()+"/corrupt.ini"); QVERIFY(corrupt.open(QIODevice::WriteOnly)); corrupt.write("[omnuv]\nenrollments=broken-json\n"); corrupt.close();
        OmnuvEnrollmentJournal damaged(false,corrupt.fileName()); QVERIFY(!damaged.reserve(scope,&b));
        QVERIFY2(damaged.error().contains("corrupt.ini") && damaged.error().contains("damaged"), qPrintable(damaged.error()));
        // A settings file nobody can open, root included: a directory in its place.
        QVERIFY(QDir(dir.path()).mkpath("a-directory.ini"));
        OmnuvEnrollmentJournal unopenable(false,dir.path()+"/a-directory.ini"); QVERIFY(!unopenable.reserve(scope,&b));
        QVERIFY2(unopenable.error().contains("a-directory.ini") && unopenable.error().contains("cannot be read"), qPrintable(unopenable.error()));
        QVERIFY(reopened.reserve(scope,&b)); QVERIFY2(reopened.error().isEmpty(), qPrintable(reopened.error()));
    }
    // 5 October 2026: one sentence for every failure hid an installer's
    // portable.dat for a week, so the reason names what failed, and a held
    // lock names the process holding it.
    void aReservationPastAHeldLockNamesTheHolder() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = dir.path()+"/saved.ini";
        const QJsonObject scope{{"core_url","https://core.example.test"},{"account_id","a"},{"project_id","p"},{"network_id","n"}};
        QLockFile held(path+".journal-lock"); QVERIFY(held.tryLock(0));
        OmnuvEnrollmentJournal journal(false,path); QJsonObject record;
        QVERIFY(!journal.reserve(scope,&record));
        QVERIFY2(journal.error().contains(QStringLiteral("process %1").arg(QCoreApplication::applicationPid())), qPrintable(journal.error()));
    }
    // 1350: a reservation made while another holder has the journal's lock
    // waits for it, rather than failing at once as "could not be saved".
    void aReservationWaitsForTheJournalLockBriefly() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString path = dir.path()+"/saved.ini";
        const QJsonObject scope{{"core_url","https://core.example.test"},{"account_id","a"},{"project_id","p"},{"network_id","n"}};
        std::atomic<bool> held{false};
        std::thread other([&]() {
            QLockFile lock(path+".journal-lock"); if (!lock.tryLock(1000)) return;
            held = true; std::this_thread::sleep_for(std::chrono::milliseconds(300));
        });
        while (!held) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        OmnuvEnrollmentJournal journal(false,path); QJsonObject record;
        const bool reserved = journal.reserve(scope,&record);
        other.join();
        QVERIFY2(reserved, "a lock held for 300 ms made the reservation fail");
    }
    void enrollmentWithoutSelectedProjectDoesNotUseTheDefaultProject() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_projectId.clear(); s.fetchDeviceKey();
        QVERIFY(s.m_tunnel->operationError().contains("Choose a project"));
        for (const auto& call:server.calls) QVERIFY(!call.path.startsWith("/v1/networks"));
    }
    void failedCredentialRemovalIsVisibleAfterSignoutAndRevocation() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL", server.url()); OmnuvSession s;
        s.m_clearToken=[]() { return false; };
        s.signOut(); QVERIFY(!s.signedIn()); QVERIFY(!s.credentialWarning().isEmpty());
        const auto warning=s.credentialWarning(); s.setStatus(QString()); s.refresh(true);
        QCOMPARE(s.credentialWarning(), warning);
        s.m_token="fixture"; s.accessTakenBack();
        QVERIFY(!s.signedIn()); QVERIFY(s.credentialWarning().contains("revoked"));
        s.m_clearToken=[]() { return true; }; s.signOut();
        QVERIFY(s.credentialWarning().isEmpty());
    }
    void credentialWarningSurvivesSignInIdentityAndMachineRefresh() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); int saves=0;
        s.m_storeToken=[&saves](const QString&) { ++saves; return false; };
        s.m_deviceCode="fixture-code"; s.poll();
        QTRY_VERIFY(server.find("/v1/auth/device/token")>=0);
        int firstIdentity=server.find("/v1/me");
        server.answer(server.find("/v1/auth/device/token"),200,R"({"token":"fixture-new-token"})");
        QTRY_VERIFY(s.signedIn()); QCOMPARE(saves,1);
        QVERIFY(!s.credentialWarning().isEmpty()); const auto warning=s.credentialWarning();
        QTRY_VERIFY(server.find("/v1/me",firstIdentity+1)>=0);
        s.m_windowVisible=false;
        server.answer(server.find("/v1/me",firstIdentity+1),200,identity());
        QTRY_VERIFY(server.find("/v1/instances?project=a")>=0);
        server.answer(server.find("/v1/instances?project=a"),200,"[]");
        QTRY_VERIFY(s.m_identityKnown);
        QTest::qWait(50); QCOMPARE(s.credentialWarning(),warning);
        QCOMPARE(s.property("credentialWarning").toString(),warning);
        QVERIFY(s.status().isEmpty());
        s.m_storeToken=[](const QString&) { return true; }; s.saveToken("fixture-only");
        QVERIFY(s.credentialWarning().isEmpty());
        s.m_storeToken=[](const QString&) { return false; }; s.saveToken("fixture-only");
        s.signOut(); QVERIFY(s.credentialWarning().isEmpty());
    }
    void invalidIdentityPreservesLastGoodState_data() {
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("syntax")<<QByteArray("{");
        QTest::newRow("array")<<QByteArray("[]");
        QTest::newRow("missing")<<QByteArray("{}");
        auto object=QJsonDocument::fromJson(identity()).object();
        object["projects"]=QJsonObject{};
        QTest::newRow("projects-object")<<QJsonDocument(object).toJson();
        object["projects"]=QJsonArray{42};
        QTest::newRow("project-not-object")<<QJsonDocument(object).toJson();
        object["projects"]=QJsonArray{QJsonObject{{"id","a"}}};
        QTest::newRow("missing-name")<<QJsonDocument(object).toJson();
        auto p=QJsonObject{{"id","a"},{"name","A"}};
        object["projects"]=QJsonArray{p,p};
        QTest::newRow("duplicate-id")<<QJsonDocument(object).toJson();
        object=QJsonDocument::fromJson(identity()).object(); object["email"]=42;
        QTest::newRow("email-type")<<QJsonDocument(object).toJson();
    }
    void invalidIdentityPreservesLastGoodState() {
        QFETCH(QByteArray,body); HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.m_accountEmail="previous@example.test"; s.machines()->replace({machine("a","a.internal")});
        QTRY_VERIFY(server.find("/v1/me")>=0);
        server.answer(server.find("/v1/me"),200,body);
        QTRY_VERIFY(!s.readProblem().isEmpty());
        QCOMPARE(s.projectId(),QString("a")); QCOMPARE(s.accountEmail(),QString("previous@example.test"));
        QCOMPARE(s.machines()->idAt(0),QString("a")); QVERIFY(!s.noProject());
        auto problem=s.readProblem();
        s.refresh(); QTRY_VERIFY(server.find("/v1/instances?project=a")>=0);
        server.answer(server.find("/v1/instances?project=a"),200,"[]");
        QTRY_COMPARE(s.machines()->rowCount(),0); QCOMPARE(s.readProblem(),problem);
        int count=server.calls.size(); s.retryReads();
        QTRY_VERIFY(server.find("/v1/me",count)>=0);
        server.answer(server.find("/v1/me",count),200,identity({}));
        QTRY_VERIFY(s.noProject()); QVERIFY(s.readProblem().isEmpty());
    }
    void invalidInitialIdentityDoesNotMeanNoProjects() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        QTRY_VERIFY(server.find("/v1/me")>=0); server.answer(server.find("/v1/me"),200,"{}");
        QTRY_VERIFY(!s.readProblem().isEmpty()); QVERIFY(!s.m_identityKnown); QVERIFY(!s.noProject());
        QCOMPARE(server.find("/v1/instances"),-1);
    }
    void invalidMachineListPreservesRows_data() {
        QTest::addColumn<QByteArray>("body");
        QTest::newRow("syntax")<<QByteArray("[");
        QTest::newRow("object")<<QByteArray("{}");
        QTest::newRow("null")<<QByteArray("null");
        QTest::newRow("scalar-entry")<<QByteArray("[42]");
        auto m=machine("a","a.internal"); m.remove("status");
        QTest::newRow("missing-status")<<QJsonDocument(QJsonArray{m}).toJson();
        m=machine("a","a.internal"); m["private_name"]=42;
        QTest::newRow("host-type")<<QJsonDocument(QJsonArray{m}).toJson();
        m=machine("a","a.internal");
        QTest::newRow("duplicate-id")<<QJsonDocument(QJsonArray{m,m}).toJson();
    }
    void invalidMachineListPreservesRows() {
        QFETCH(QByteArray,body); HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.machines()->replace({machine("a","a.internal")}); s.refresh();
        QTRY_VERIFY(server.find("/v1/instances?project=a")>=0);
        int first=server.find("/v1/instances?project=a"); server.answer(first,200,body);
        QTRY_VERIFY(!s.readProblem().isEmpty()); QCOMPARE(s.machines()->idAt(0),QString("a"));
        s.refresh(); QTRY_VERIFY(server.find("/v1/instances?project=a",first+1)>=0);
        server.answer(server.find("/v1/instances?project=a",first+1),200,"[]");
        QTRY_COMPARE(s.machines()->rowCount(),0); QVERIFY(s.readProblem().isEmpty());
    }
    void additiveAndPendingMachineFieldsRemainCompatible() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        auto m=machine("a",""); m["private_name"]=QJsonValue::Null; m["stream_app"]=QJsonValue::Null;
        m["status"]="FutureState"; m["future_field"]=QJsonObject{{"nested",true}};
        s.refresh(); QTRY_VERIFY(server.find("/v1/instances?project=a")>=0);
        server.answer(server.find("/v1/instances?project=a"),200,QJsonDocument(QJsonArray{m}).toJson());
        QTRY_COMPARE(s.machines()->idAt(0),QString("a")); QVERIFY(s.readProblem().isEmpty());
    }
    void fixturePreservesSavedAccountAndFirstRun_data() {
        QTest::addColumn<bool>("hasRun"); QTest::newRow("first-run")<<false; QTest::newRow("later-run")<<true;
    }
    void fixturePreservesSavedAccountAndFirstRun() {
        QFETCH(bool,hasRun); QSettings settings;
        settings.setValue("omnuv/hasRunBefore",hasRun); settings.setValue("omnuv/coreUrl","https://saved.invalid");
        settings.setValue("omnuv/projectId","saved-project"); settings.sync();
        const auto keys=settings.allKeys(); QVariantMap before;
        for(const auto& key:keys) before[key]=settings.value(key);
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        QCOMPARE(s.m_token,QString("fixture-token")); QCOMPARE(s.coreUrl(),QString::fromUtf8(server.url()));
        QVERIFY(!s.shouldStartHidden()); QVERIFY(!s.shouldStartHidden());
        QVERIFY(!s.autostart()->supported()); QVERIFY(!s.autostart()->enabled());
        s.autostart()->setEnabled(true); s.autostart()->setEnabled(false);
        s.saveToken("fixture-not-persisted"); s.signOut(); s.setCoreUrl("http://127.0.0.1:1");
        settings.sync(); QVariantMap after;
        for(const auto& key:settings.allKeys()) after[key]=settings.value(key);
        QCOMPARE(after,before);
    }
    void pendingPairingCanArriveLateAndCancellationStopsRetries() {
        ControlledNetwork net; OmnuvPairing pairing(&net);
        QSignalSpy delivered(&pairing,&OmnuvPairing::delivered);
        // An overlay address: since BUYER-12 the login is sent to nothing else,
        // and the name is resolved first, so the request is asynchronous.
        pairing.deliver("10.208.0.9","1234","test","10.0.0.1","test","fixture-only","10.208.0.9");
        QTRY_COMPARE(net.calls.size(),1);
        QCOMPARE(net.calls[0]->request().attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
                 int(QNetworkRequest::ManualRedirectPolicy));
        net.calls[0]->complete(200,R"({"pairings":[]})");
        QTRY_COMPARE(net.calls.size(),2);
        net.calls[1]->complete(200,R"({"pairings":[{"id":"0123456789abcdef0123456789abcdef","address":"10.0.0.1"}]})");
        QTRY_COMPARE(net.calls.size(),3);
        QCOMPARE(net.calls[2]->operation(),QNetworkAccessManager::PostOperation);
        net.calls[2]->complete(200,R"({"status":true})");
        QCOMPARE(delivered.count(),1);
        pairing.deliver("10.208.0.9","5678","test","10.0.0.1","test","fixture-only","10.208.0.9");
        QTRY_COMPARE(net.calls.size(),4);
        net.calls[3]->complete(200,R"({"pairings":[]})");
        pairing.cancel(); QTest::qWait(600); QCOMPARE(net.calls.size(),4);
    }
    void cancellingPairingAbortsOutstandingCredentialRequest() {
        ControlledNetwork net; OmnuvPairing pairing(&net);
        QSignalSpy delivered(&pairing,&OmnuvPairing::delivered);
        QSignalSpy failed(&pairing,&OmnuvPairing::failed);
        pairing.deliver("10.208.0.9","1234","test","","test","fixture-only","10.208.0.9");
        QTRY_COMPARE(net.calls.size(),1);
        auto reply=net.calls[0]; pairing.cancel();
        QVERIFY(reply->aborted); QCOMPARE(delivered.count(),0); QCOMPARE(failed.count(),0);
        // And cancelled while the name is still resolving: nothing is ever sent.
        pairing.deliver("10.208.0.9","1234","test","","test","fixture-only","10.208.0.9");
        pairing.cancel(); QTest::qWait(200);
        QCOMPARE(net.calls.size(),1);
    }
    void cancelledStartCannotReappear() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); s.signIn();
        QTRY_VERIFY(server.find("/v1/auth/device")>=0);
        s.cancelSignIn();
        server.answer(server.find("/v1/auth/device"),200,R"({"device_code":"old","user_code":"OLD","interval":1})");
        QTest::qWait(80);
        QVERIFY(s.userCode().isEmpty()); QVERIFY(!s.busy()); QVERIFY(!s.m_pollTimer.isActive()); QVERIFY(!s.signedIn());
    }
    void cancelledPollCannotInstallTokenAndPollsAreSingleFlight() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); s.m_deviceCode="old";
        s.poll(); s.poll(); s.poll();
        QTRY_COMPARE(server.count("/v1/auth/device/token"),1);
        s.cancelSignIn();
        server.answer(server.find("/v1/auth/device/token"),200,R"({"token":"discarded-test-token"})");
        QTest::qWait(80);
        QVERIFY(!s.signedIn()); QVERIFY(!s.m_pollPending);
        QCOMPARE(server.count("/v1/auth/device/token"),1);
    }
    // H20: a poll that fails in passing is polled again, and the approval the
    // person already gave is collected; only Core saying no ends it.
    void aPollThatFailsInPassingKeepsWaiting() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); s.m_deviceCode="approved"; s.m_codeDeadline.setRemainingTime(60000);
        s.poll(); QTRY_COMPARE(server.count("/v1/auth/device/token"),1);
        server.answer(server.find("/v1/auth/device/token"),503,R"({"error":"unavailable"})");
        QTRY_VERIFY(!s.m_pollPending);
        QCOMPARE(s.m_deviceCode,QString("approved"));
        QVERIFY(s.status().contains("still waiting"));
        s.poll(); QTRY_COMPARE(server.count("/v1/auth/device/token"),2);
        server.answer(server.find("/v1/auth/device/token",server.find("/v1/auth/device/token")+1),200,R"({"token":"collected-after-a-503"})");
        QTRY_VERIFY(s.signedIn());
    }
    void pendingPollExpiresEvenIfTheNextRequestNeverFinishes() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); s.signIn();
        QTRY_VERIFY(server.find("/v1/auth/device")>=0);
        server.answer(server.find("/v1/auth/device"),200,
                      R"({"device_code":"test","user_code":"TEST","interval":2147483647,"expires_in":1})");
        QTRY_VERIFY(!s.userCode().isEmpty());
        s.poll(); QTRY_COMPARE(server.count("/v1/auth/device/token"),1);
        server.answer(server.find("/v1/auth/device/token"),202,"{}");
        QTRY_VERIFY(!s.m_pollPending);
        s.poll(); QTRY_COMPARE(server.count("/v1/auth/device/token"),2);
        QTRY_VERIFY(s.userCode().isEmpty());
        QVERIFY(!s.m_pollTimer.isActive()); QVERIFY(!s.m_pollPending);
        QVERIFY(s.status().contains("expired"));
    }
    void aCodePastItsTimeStopsWaiting() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); s.m_deviceCode="stale"; s.m_codeDeadline.setRemainingTime(0);
        s.poll(); QTRY_COMPARE(server.count("/v1/auth/device/token"),1);
        server.answer(server.find("/v1/auth/device/token"),503,"{}");
        QTRY_VERIFY(s.m_deviceCode.isEmpty());
        QVERIFY(s.status().contains("expired"));
    }
    // H23: refused, expired and used are three answers; Core's words say which.
    void aRefusalSaysCoresReason() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); s.m_deviceCode="used"; s.m_codeDeadline.setRemainingTime(60000);
        s.poll(); QTRY_COMPARE(server.count("/v1/auth/device/token"),1);
        server.answer(server.find("/v1/auth/device/token"),400,R"({"error":"that code has already been used"})");
        QTRY_VERIFY(s.m_deviceCode.isEmpty());
        QVERIFY2(s.status().contains("already been used"), qPrintable(s.status()));
    }
    void supersededStartCannotOverwriteNewCode() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s;
        s.signOut(); s.signIn(); QTRY_VERIFY(server.find("/v1/auth/device")>=0);
        int first=server.find("/v1/auth/device");
        s.signIn(); QTRY_VERIFY(server.find("/v1/auth/device",first+1)>=0);
        server.answer(server.find("/v1/auth/device",first+1),200,R"({"device_code":"new","user_code":"NEW","interval":60})");
        QTRY_COMPARE(s.userCode(),QString("NEW"));
        server.answer(first,200,R"({"device_code":"old","user_code":"OLD","interval":1})");
        QTest::qWait(80); QCOMPARE(s.userCode(),QString("NEW"));
    }
    void machineRepliesFromPreviousProjectAreIgnored_data() {
        QTest::addColumn<int>("status"); QTest::newRow("late success")<<200; QTest::newRow("late revocation")<<401;
    }
    void machineRepliesFromPreviousProjectAreIgnored() {
        QFETCH(int,status); HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.refresh(); QTRY_VERIFY(server.find("/v1/instances?project=a")>=0);
        int old=server.find("/v1/instances?project=a");
        s.selectProject("b"); QTRY_VERIFY(server.find("/v1/instances?project=b")>=0);
        server.answer(server.find("/v1/instances?project=b"),200,QJsonDocument(QJsonArray{machine("b","b.internal")}).toJson());
        QTRY_COMPARE(s.machines()->idAt(0),QString("b"));
        server.answer(old,status,QJsonDocument(QJsonArray{machine("a","a.internal")}).toJson());
        QTest::qWait(80); QCOMPARE(s.projectId(),QString("b")); QCOMPARE(s.machines()->idAt(0),QString("b")); QVERIFY(s.signedIn());
    }
    // BUYER-13: signing out takes this device off the buyer's network, at Core
    // (while the token still works) and locally; access taken back stops it
    // locally without asking a Core that no longer accepts the token.
    void signingOutTakesThisDeviceOffItsNetwork() {
        // A real session against the held server rather than a fixture one: a
        // fixture session sends nothing to Core on sign-out, by design.
        HeldServer server; qunsetenv("OMNUV_FIXTURE_URL"); OmnuvSession s; s.setCoreUrl(QString::fromUtf8(server.url())); prepare(s);
        FixtureTunnel daemon; daemon.hasIdentity=daemon.verified=true; daemon.state=2; daemon.revision="joined";
        // Stated in full: a real session's scope depends on sign-in state this
        // test does not build, and the tunnel refuses a membership missing any of
        // these five — rightly, since it would not know which one it is stopping.
        daemon.membership=QJsonObject{{"core_url",QString::fromUtf8(server.url())},{"account_id","account-a"},
            {"project_id","a"},{"network_id","network-a"},{"device_id","device-a"}};
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->check(); QCOMPARE(s.m_tunnel->membership(),daemon.membership);
        s.m_token="fixture-token";
        s.signOut();
        QVERIFY2(daemon.commands.contains("stop-v1"),"the tunnel was left on the buyer's network after sign-out");
        QTRY_VERIFY2(server.find("/v1/networks/network-a/devices/device-a")>=0,"Core was not asked to remove this device");
        QVERIFY(server.find("/v1/devices/tokens/current")>=0);
    }
    void accessTakenBackStopsTheMembershipWithoutAskingCore() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        FixtureTunnel daemon; daemon.hasIdentity=daemon.verified=true; daemon.state=2; daemon.revision="joined";
        daemon.membership=s.networkScope(); daemon.membership["network_id"]="network-a"; daemon.membership["device_id"]="device-a";
        s.m_tunnel->m_request=[&](const QString& line) { return daemon.answer(line); };
        s.m_tunnel->check();
        s.m_token="dead-token"; s.accessTakenBack();
        QVERIFY2(daemon.commands.contains("stop-v1"),"a device whose access was taken back stayed on the network");
        QTest::qWait(80);
        QCOMPARE(server.find("/v1/networks/network-a/devices/device-a"),-1);
    }
    // BUYER-12: the machine's admin login goes only to an address on the
    // project network, and a name that resolves anywhere else is refused before
    // any request is made.
    void pairingLoginGoesOnlyToAnOverlayAddress() {
        QCOMPARE(OmnuvPairing::overlayAddress({QHostAddress("10.208.0.7")}),QString("10.208.0.7"));
        QCOMPARE(OmnuvPairing::overlayAddress({QHostAddress("192.168.1.9"),QHostAddress("10.215.255.254")}),QString("10.215.255.254"));
        for (const auto* outside : {"10.207.255.255","10.216.0.0","127.0.0.1","192.168.100.85","100.64.0.1"})
            QVERIFY2(OmnuvPairing::overlayAddress({QHostAddress(outside)}).isEmpty(),outside);
        QVERIFY(OmnuvPairing::overlayAddress({}).isEmpty());
    }
    void pairingToANameOffTheOverlaySendsNothing() {
        // A network that records every request, so "nothing was sent" is a
        // count of what the pairing itself asked, not of a server it would
        // never have reached.
        ControlledNetwork net; OmnuvPairing pairing(&net);
        QSignalSpy failed(&pairing,&OmnuvPairing::failed);
        // Resolves, and resolves to loopback — off the overlay.
        pairing.deliver("localhost","1234","test-client","10.208.0.9","sunshine","admin-secret","10.208.0.9");
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(),1,5000);
        QVERIFY(failed.first().at(0).toString().contains("private network"));
        QTest::qWait(100);
        QCOMPARE(net.calls.size(),0);
    }
    void identityReplyCannotRestoreSignedOutSession_data() {
        QTest::addColumn<int>("status"); QTest::newRow("success")<<200; QTest::newRow("revocation")<<401;
    }
    void identityReplyCannotRestoreSignedOutSession() {
        QFETCH(int,status); HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.fetchIdentity(); QTRY_VERIFY(server.find("/v1/me")>=0);
        s.signOut(); s.m_token="new-session"; // a later successful sign-in
        server.answer(server.find("/v1/me"),status,R"({"email":"old@test.invalid","projects":[{"id":"old","name":"Old"}]})");
        QTest::qWait(80); QVERIFY(s.accountEmail().isEmpty()); QVERIFY(s.projectIds().isEmpty()); QCOMPARE(s.m_token,QString("new-session"));
    }
    void targetsSurviveReorderButNotReplacementOrContextChange() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        auto a=machine("a","a.internal"),b=machine("b","b.internal");
        s.machines()->replace({a,b}); auto target=s.connectionTarget(0); QVERIFY(!target.isEmpty());
        s.machines()->replace({b,a}); QCOMPARE(s.targetRow(target),1);
        a["private_name"]="changed.internal"; s.machines()->replace({b,a}); QCOMPARE(s.targetRow(target),-1);
        a["private_name"]="a.internal"; s.machines()->replace({a,b}); QCOMPARE(s.targetRow(target),0);
        s.signOut(); s.m_token="different-account"; QCOMPARE(s.targetRow(target),-1);
    }
    // Pairing by certificate (phase 4): Core's answer is pinned only on the
    // host that is the Sunshine Core describes, only once it admits this
    // device, and only as one parseable certificate.
    void aStreamIdentityIsAdoptedOnlyWhereItBelongs() {
        const auto pem=QString::fromLatin1(IdentityManager::get()->getCertificate());
        QVERIFY(pem.contains("BEGIN CERTIFICATE"));
        auto answer=[&](const char* unique,bool admitted,bool allowed,const QString& certificate) {
            return QJsonObject{{"unique_id",unique},{"certificate",certificate},{"admitted",admitted},{"allowed",allowed}};
        };
        using A=OmnuvSession::Adoption;
        NvComputer computer{}; computer.uuid="E014F010-AAAA";
        QCOMPARE(OmnuvSession::adoptIdentity(&computer,200,answer("e014f010-aaaa",false,true,pem)),A::Wait);
        QVERIFY(computer.serverCert.isNull());
        QCOMPARE(OmnuvSession::adoptIdentity(&computer,200,answer("E014F010-AAAA",false,false,pem)),A::No);
        QCOMPARE(OmnuvSession::adoptIdentity(&computer,200,answer("another-sunshine",true,true,pem)),A::No);
        QCOMPARE(OmnuvSession::adoptIdentity(&computer,200,answer("E014F010-AAAA",true,true,"not a certificate")),A::No);
        QCOMPARE(OmnuvSession::adoptIdentity(&computer,404,answer("E014F010-AAAA",true,true,pem)),A::No);
        QCOMPARE(OmnuvSession::adoptIdentity(nullptr,200,answer("E014F010-AAAA",true,true,pem)),A::No);
        QVERIFY(computer.serverCert.isNull());
        QCOMPARE(OmnuvSession::adoptIdentity(&computer,200,answer("e014f010-aaaa",true,true,pem)),A::Adopted);
        QCOMPARE(computer.serverCert.toPem(),QSslCertificate(pem.toLatin1(),QSsl::Pem).toPem());
    }
    void theDeviceCertificateIsRegisteredOncePerDevice() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        // No membership, no device: nothing is asked.
        s.registerStreamCertificate(); QTest::qWait(50);
        QCOMPARE(server.count("/v1/devices/dev-1/stream-certificate"),0);
        s.m_tunnel->m_membership=QJsonObject{{"device_id","dev-1"},{"network_id","n"}};
        s.registerStreamCertificate();
        QTRY_COMPARE(server.count("/v1/devices/dev-1/stream-certificate"),1);
        const int at=server.find("/v1/devices/dev-1/stream-certificate");
        QCOMPARE(server.calls[at].method,QByteArray("PUT"));
        QCOMPARE(QJsonDocument::fromJson(server.calls[at].body).object().value("certificate").toString(),
                 QString::fromLatin1(IdentityManager::get()->getCertificate()));
        server.answer(at,200,R"({"device_id":"dev-1","fingerprint":"ab"})");
        s.registerStreamCertificate(); QTest::qWait(80);
        QCOMPARE(server.count("/v1/devices/dev-1/stream-certificate"),1);
        // Play registers again, whatever was registered.
        s.registerStreamCertificate(true);
        QTRY_COMPARE(server.count("/v1/devices/dev-1/stream-certificate"),2);
        // A failure other than 404 is asked again on a later tick.
        server.answer(server.find("/v1/devices/dev-1/stream-certificate",at+1),503,"{}");
        QTRY_VERIFY(s.m_streamCertificateFor.isEmpty());
    }
    // A key join learns its device id from Core and keeps it per Core; the
    // membership's id wins when there is one, and a fixture reads nothing saved.
    void thisDeviceIsItsMembershipsOrTheKeyJoinsPerCore() {
        QCOMPARE(OmnuvSession::keyDeviceSetting("https://api.omnuv.com"), OmnuvSession::keyDeviceSetting("https://api.omnuv.com/"));
        QVERIFY(OmnuvSession::keyDeviceSetting("https://api.omnuv.com") != OmnuvSession::keyDeviceSetting("https://other.example.test"));
        OmnuvSession::setCoreUrlOverride("https://override.example.test/");
        QCOMPARE(OmnuvSession::configuredCoreUrl(), QString("https://override.example.test"));
        OmnuvSession::setCoreUrlOverride(QString());
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        QSettings().setValue(OmnuvSession::keyDeviceSetting(s.m_coreUrl), "key-device");
        QCOMPARE(s.thisDeviceId(), QString());   // a fixture reads nothing saved
        s.m_tunnel->m_membership=QJsonObject{{"device_id","member-device"}};
        QCOMPARE(s.thisDeviceId(), QString("member-device"));
        QSettings().remove(OmnuvSession::keyDeviceSetting(s.m_coreUrl));
    }
    void withoutAHostTheCertificateRouteAnswersAtOnce() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.machines()->replace({machine("a","a.internal")}); auto target=s.connectionTarget(0);
        s.m_tunnel->m_membership=QJsonObject{{"device_id","dev-1"}};
        QSignalSpy answered(&s,&OmnuvSession::streamIdentityAnswered);
        s.adoptStreamIdentity(nullptr,target);
        QCOMPARE(answered.count(),1);
        QCOMPARE(answered.first().at(0).toString(),QString("a.internal"));
        QCOMPARE(answered.first().at(1).toBool(),false);
        QTest::qWait(50); QCOMPARE(server.count("/v1/instances/a/stream-identity?device=dev-1"),0);
    }
    void cancelledDeploymentLookupCannotCollectCredentials() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.machines()->replace({machine("a","a.internal")}); auto target=s.connectionTarget(0);
        s.deliverPin(target,"1234"); QTRY_VERIFY(server.find("/v1/deployments?project=a")>=0);
        s.selectProject("b");
        server.answer(server.find("/v1/deployments?project=a"),200,R"([{"id":"d","instance_id":"a"}])");
        QTest::qWait(80); QCOMPARE(server.find("/v1/deployments/d/stream-credentials/claim"),-1); QVERIFY(!s.m_pairScope);
    }
    void lostClaimReplyRetriesSameAttemptAndCancellationClosesIt() {
        HeldServer server; qputenv("OMNUV_FIXTURE_URL",server.url()); OmnuvSession s; prepare(s);
        s.machines()->replace({machine("a","a.internal")}); auto target=s.connectionTarget(0);
        s.deliverPin(target,"1234"); QTRY_VERIFY(server.find("/v1/deployments?project=a")>=0);
        server.answer(server.find("/v1/deployments?project=a"),200,R"([{"id":"d","instance_id":"a"}])");
        const QByteArray path="/v1/deployments/d/stream-credentials/claim";
        QTRY_VERIFY(server.find(path)>=0); int first=server.find(path);
        server.answer(first,503,"{}");
        QTRY_VERIFY_WITH_TIMEOUT(server.find(path,first+1)>=0,7000);
        int second=server.find(path,first+1); QCOMPARE(server.calls[first].body,server.calls[second].body);
        s.finishPairing(); QTRY_VERIFY(server.find("/v1/deployments/d/stream-credentials/complete")>=0);
        // The same attempt closes, and says it was not delivered: since BUYER-11
        // (22 September) a pairing that did not work gives the login back rather
        // than spending it. This compared the whole body with the claim's, which
        // predates `delivered`.
        const auto claimed=QJsonDocument::fromJson(server.calls[first].body).object();
        const auto completed=QJsonDocument::fromJson(server.calls[server.find("/v1/deployments/d/stream-credentials/complete")].body).object();
        QCOMPARE(completed.value("attempt_id"),claimed.value("attempt_id"));
        QCOMPARE(completed.value("delivered"),QJsonValue(false));
        QVERIFY(!s.m_pairScope);
    }
};

int main(int argc,char** argv) {
    QApplication app(argc,argv);
    QTemporaryDir settings;
    QSettings::setPath(QSettings::NativeFormat,QSettings::UserScope,settings.path());
    qputenv("ONV_TUNNEL_DIR",settings.path().toUtf8());
    OmnuvSessionTest test; return QTest::qExec(&test,argc,argv);
}
#include "session_test.moc"
