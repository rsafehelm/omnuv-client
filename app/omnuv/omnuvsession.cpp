#include "omnuvsession.h"
#include "coretls.h"
#include "machinemodel.h"
#include "tray.h"
#include "appearance.h"
#include "autostart.h"
#include "credentials.h"
#include "pairing.h"
#include <QUuid>
#include <QMap>
#include <algorithm>
#include <memory>

#include "backend/computermanager.h"
#include "backend/nvcomputer.h"
#include "backend/identitymanager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QDesktopServices>
#include <QClipboard>
#include <QProcess>
#include <QGuiApplication>
#include <QReadWriteLock>
#include <QSettings>
#include <QRegularExpression>
#include <QLocale>
#include <QDateTime>
#include <QHash>
#include <QStandardPaths>
#include <QUrl>
#include <QUrlQuery>
#include <QSysInfo>
#include <QtQml>

// How often the machine list is refreshed while the window is open. A machine
// takes minutes to start, so this is about a person watching one come up, not
// about being current to the second.
// **One minute, whether or not anybody is watching.**
//
// The plan called for 15 s with the window open and 60 s with only the tray,
// on the reasoning that a person waiting for a machine to come up wants it to
// feel immediate. The operator chose a single minute instead, and it is the
// better default: four times less load on Core for every resident client in
// the fleet, and that number grows with the business while the number of
// people staring at a window does not.
//
// The visible/hidden distinction is kept in the code because it costs nothing
// and the decision may be revisited — but today both sides are the same.
static const int kRefreshVisibleMs = 60 * 1000;
static const int kRefreshHiddenMs = 60 * 1000;

// How long to keep asking Core for a machine's one-time streaming login before
// telling the person it is still setting itself up.
//
// `waiting` is the honest answer while the machine's recipe is still running:
// the guest writes the login on the last line of its install, the provider's
// agent reads it on its next status report, and Core has it a moment after
// that. So the wait is one agent poll, not one install — a minute is generous
// and, unlike a longer one, it ends while the person is still watching.
//
// Asking again costs nothing. Core spends the credential in the statement that
// returns it, and a `waiting` read has no credential to spend.
static const int kLoginTries = 12;
static const int kLoginIntervalMs = 5 * 1000;
// How long Play waits for a machine to admit a device Core already allows:
// the agent's pass and the machine's converger (each about a minute at most),
// and Sunshine's restart once nobody streams.
static const int kAdmitTries = 30;
static const int kAdmitIntervalMs = 3 * 1000;
// How long the identity question waits for the tunnel service's first reading.
static const int kMembershipWaitMs = 10 * 1000;

namespace {
bool nonemptyString(const QJsonObject& object, const char* key)
{
    return object.value(QLatin1String(key)).isString()
        && !object.value(QLatin1String(key)).toString().trimmed().isEmpty();
}

// Validate the identity fields used for scoping before changing any state.
// Unknown fields and future status/role values remain compatible.
bool validProjects(const QJsonValue& projects)
{
    if (!projects.isArray()) return false;
    QSet<QString> ids;
    for (const auto& value : projects.toArray()) {
        if (!value.isObject()) return false;
        const auto project = value.toObject();
        if (!nonemptyString(project, "id") || !nonemptyString(project, "name")
            || ids.contains(project["id"].toString())) return false;
        ids.insert(project["id"].toString());
    }
    return true;
}

bool validMachines(const QJsonDocument& doc)
{
    if (!doc.isArray()) return false;
    QSet<QString> ids;
    for (const auto& value : doc.array()) {
        if (!value.isObject()) return false;
        const auto machine = value.toObject();
        if (!nonemptyString(machine, "id") || !nonemptyString(machine, "name")
            || !nonemptyString(machine, "status") || ids.contains(machine["id"].toString())) return false;
        ids.insert(machine["id"].toString());
        // These fields can be absent or null while a machine is being placed.
        for (const auto key : {"private_name", "private_host", "private_ip", "stream_app", "default_user", "last_error"}) {
            const auto field = machine.value(QLatin1String(key));
            if (!field.isUndefined() && !field.isNull() && !field.isString()) return false;
        }
    }
    return true;
}
}

namespace {
QString& coreUrlOverride()
{
    static QString url;
    return url;
}
}

void OmnuvSession::setCoreUrlOverride(const QString& url)
{
    QString trimmed = url.trimmed();
    while (trimmed.endsWith(QLatin1Char('/'))) trimmed.chop(1);
    coreUrlOverride() = trimmed;
}

OmnuvSession::OmnuvSession(QObject* parent)
    : QObject(parent),
      // The slot of the Core this session talks to, and no other: see
      // credentials.h.
      m_storeToken([this](const QString& token) { return m_fixture || OmnuvCredentials::store(tokenOrigin(), token); }),
      m_clearToken([this]() {
          return m_fixture || OmnuvCredentials::clear(tokenOrigin(), OmnuvCredentials::origin(
              QSettings().value(QStringLiteral("omnuv/coreUrl")).toString()));
      }),
      m_machines(new MachineModel(this)),
      m_estate(new OmnuvEstate([this](const QString& path) { return m_net.get(request(path, true)); }, this)),
      m_tunnel(new OmnuvTunnel(this)),
      m_autostart(new OmnuvAutostart(this)),
      // Built here rather than left to a QML singleton so that it has read
      // the system's two settings, and written its one line to the log,
      // before anything asks. Nothing in QML has to mention it for that to
      // be true.
      m_appearance(new OmnuvAppearance(this)),
      // Shares the session's network access manager: one connection pool, one
      // proxy policy, and the machine's certificate decision is per-request.
      m_pairing(new OmnuvPairing(&m_net, this))
{
    // Honour a Core's Strict-Transport-Security, as the update checker does.
    m_net.setStrictTransportSecurityEnabled(true);
    QSettings settings;
    if (m_fixture) {
        // **A guest in somebody else's house.** `OMNUV_FIXTURE_URL` is how the
        // two loops photograph a populated window against
        // `deployment/client-linux/fixture-core.py` — and the Windows rig is
        // signed in to production, with a real token in Credential Manager and
        // a saved address the end-to-end harness depends on. So a fixture run
        // reads neither and writes neither: the address is the variable, the
        // token is the one string only the fixture accepts, and every place
        // below that would remember or forget something asks `m_fixture`
        // first. A real token is never sent to a fixture, because it is never
        // loaded.
        m_coreUrl = qEnvironmentVariable("OMNUV_FIXTURE_URL");
        m_token = QStringLiteral("fixture-token");
        qInfo() << "omnuv: fixture session against" << m_coreUrl << "- saved account and startup state are bypassed";
    } else {
        if (!coreUrlOverride().isEmpty()) {
            // Named for this run: beats the saved address and is never saved.
            m_coreUrl = coreUrlOverride();
            m_coreUrlOverridden = true;
        } else {
            m_coreUrl = settings.value(QStringLiteral("omnuv/coreUrl")).toString();
        }
        if (m_coreUrl.isEmpty()) {
            m_coreUrl = QString::fromLocal8Bit(qgetenv("OMNUV_CORE_URL"));
        }
        if (m_coreUrl.isEmpty()) {
            // Nobody named one, so production: nothing asks a person for it.
            m_coreUrl = productionCoreUrl();
        }
        // H2: whichever of the three it came from, an address the token cannot
        // safely go to is not used, so no token is loaded for it either. One
        // saved by an earlier version is where this bites.
        if (!m_coreUrl.isEmpty() && !OmnuvCredentials::secureCore(m_coreUrl)) {
            qWarning().noquote() << "omnuv: refusing the Core address" << m_coreUrl << "- not https";
            m_insecureCoreUrl = m_coreUrl;
            m_coreUrl.clear();
            m_coreUrlOverridden = false;
            // Held, and read by the window when it binds: the one place a
            // person sees why the address they saved is gone.
            m_status = tr("%1 is not an https:// address, so Omnuv will not sign in there. Enter its https:// address.").arg(m_insecureCoreUrl);
        }

        loadToken();
    }

    // The tunnel asks for a key only when the device has never enrolled.
    connect(m_tunnel, &OmnuvTunnel::polled, this, [this]() {
        if (!m_membershipCheckDue) return;
        m_membershipCheckDue = false;
        reconcileNetworkMembership();
    });
    connect(m_tunnel, &OmnuvTunnel::needsKey, this, &OmnuvSession::fetchDeviceKey);
    connect(m_tunnel, &OmnuvTunnel::changed, this, &OmnuvSession::observeEnrollment);
    connect(m_tunnel, &OmnuvTunnel::observationExpired, this, [this]() { ++m_enrollmentRequest; });

    // Every ending of a pairing attempt arrives on one pair of signals,
    // whether it ended at Core or at the machine. The view has one place to
    // listen and one dialog to open.
    connect(m_pairing, &OmnuvPairing::delivered, this, [this]() {
        setStatus(QString());
        emit pairingSucceeded();
    });
    connect(m_pairing, &OmnuvPairing::failed, this,
            [this](const QString& why, const QString& detail) {
        setStatus(QString());
        emit pairingFailed(why, detail);
    });

    m_pollTimer.setSingleShot(false);
    connect(&m_pollTimer, &QTimer::timeout, this, &OmnuvSession::poll);

    m_refreshTimer.setInterval(kRefreshVisibleMs);
    connect(&m_refreshTimer, &QTimer::timeout, this, [this]() { refresh(); });

    // No fetch here: the view asks when it opens, and again when a person
    // comes back to it from a stream. Doing both would send two requests every
    // time the application starts.
    if (!m_fixture) {
        // This Core's own choice; the single key every Core once shared is
        // read only when there is none, and is never written again (H13).
        m_projectId = settings.value(projectSettingKey(m_coreUrl),
                                     settings.value(QStringLiteral("omnuv/projectId"))).toString();
    }

    if (signedIn()) {
        m_refreshTimer.start();
        // **Who this person is, and what they may act on.** Everything the
        // window shows is scoped to a project, so the list has to arrive
        // before the first request that names one. It is one call, and it is
        // the same call the console makes.
        fetchIdentity();
    }
}

// `/v1/me` — the user, their organization, and every project they are a member
// of. The chosen project is kept across launches; a remembered id that is no
// longer theirs falls back to the first, because a selection that names
// nothing is worse than a default.
void OmnuvSession::fetchIdentity()
{
    // One at a time: the constructor and the window's first refresh both ask.
    if (m_identityPending) {
        return;
    }
    m_identityPending = true;
    const auto context = m_context;
    const auto sequence = ++m_identityRequest;
    QNetworkReply* reply = m_net.get(request(QStringLiteral("/v1/me"), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, context, sequence]() {
        reply->deleteLater();
        if (context != m_context || sequence != m_identityRequest) return;
        m_identityPending = false;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // **Only a 401 means the token is gone (H22).** A 403 is Core refusing
        // this request — a policy, a fenced project — with the token still
        // good, and it signed the person out. It is shown below, in Core's
        // words, like any other refusal.
        if (code == 401) {
            accessTakenBack();
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            // Asked again on the next refresh; meanwhile, said.
            const QString said = QJsonDocument::fromJson(reply->readAll()).object()
                                     .value(QStringLiteral("error")).toString().trimmed();
            setReadProblem(true, code == 0 ? tr("Could not reach %1.").arg(m_coreUrl)
                      : !said.isEmpty() ? tr("Omnuv could not say who this is: %1").arg(said)
                      : tr("Omnuv could not say who this is just now."));
            return;
        }
        QJsonParseError parsed;
        const auto doc = QJsonDocument::fromJson(reply->readAll(), &parsed);
        const auto o = doc.object();
        if (parsed.error != QJsonParseError::NoError || !doc.isObject()
            || !nonemptyString(o, "email") || !nonemptyString(o, "organization_name")
            || !nonemptyString(o, "organization_role") || !validProjects(o["projects"])) {
            setReadProblem(true, tr("Omnuv returned account details this version cannot read. Your previous account view has been kept."));
            return;
        }
        setReadProblem(true, QString());
        const QJsonArray projects = o[QStringLiteral("projects")].toArray();
        if (m_identityKnown && !m_accountId.isEmpty() && m_accountId != o.value("user_id").toString()) {
            finishPairing(); ++m_context; ++m_machineRequest;
            m_machines->clear();
            if (m_tunnel->busy()) m_tunnel->giveUp(tr("Network enrollment was cancelled because the account changed."));
            emit connectionContextChanged();
        }
        m_accountEmail = o[QStringLiteral("email")].toString();
        m_accountId = o[QStringLiteral("user_id")].toString();
        considerCanonicalCore(o.value(QStringLiteral("core")).toString());
        // The console's address, as Core names it; only an https one (or a
        // local one, for development) is ever opened.
        {
            const QUrl console(o.value(QStringLiteral("console_url")).toString().trimmed());
            const bool local = console.host() == QLatin1String("127.0.0.1") || console.host() == QLatin1String("localhost");
            m_consoleUrl = console.isValid() && !console.host().isEmpty()
                    && (console.scheme() == QLatin1String("https") || (local && console.scheme() == QLatin1String("http")))
                ? console.toString(QUrl::StripTrailingSlash) : QString();
            // StripTrailingSlash leaves a root path's slash; a link is built on it.
            while (m_consoleUrl.endsWith(QLatin1Char('/'))) m_consoleUrl.chop(1);
        }
        m_identityKnown = true;
        m_estate->setIdentity(o[QStringLiteral("organization_name")].toString(),
                              o[QStringLiteral("organization_role")].toString());

        m_projectNames.clear();
        m_projectIds.clear();
        for (const QJsonValue& v : projects) {
            const QJsonObject p = v.toObject();
            m_projectIds << p[QStringLiteral("id")].toString();
            m_projectNames << p[QStringLiteral("name")].toString();
        }
        if (!m_projectIds.contains(m_projectId)) {
            finishPairing();
            ++m_context;
            ++m_machineRequest;
            m_machines->clear();
            setReadProblem(false, QString());
            m_tunnel->clearOperationError();
            if (m_tunnel->busy()) m_tunnel->giveUp(tr("Network enrollment was cancelled because the account or project changed."));
            m_projectId = m_projectIds.value(0);
            emit connectionContextChanged();
            rememberProject();
        }
        updateNetworkScope();
        m_estate->setProject(m_projectId);
        if (m_projectIds.isEmpty()) {
            // Said once per identity read, for the person asking why the
            // window is empty; the loop's grading reads it too.
            qInfo() << "omnuv: signed in, no project";
            m_machines->clear();
        }
        emit projectsChanged();
        refresh();
    });
}

void OmnuvSession::selectProject(const QString& id)
{
    if (id == m_projectId || !m_projectIds.contains(id)) {
        return;
    }
    finishPairing();
    ++m_context;
    ++m_machineRequest;
    ++m_identityRequest;
    m_identityPending = false;
    m_tunnel->clearOperationError();
    if (m_tunnel->busy()) m_tunnel->giveUp(tr("Network enrollment was cancelled because the account or project changed."));
    m_projectId = id;
    updateNetworkScope();
    setReadProblem(false, QString());
    emit connectionContextChanged();
    rememberProject();
    emit projectsChanged();
    // The machines on screen belong to the project that was chosen a moment
    // ago; leaving them there would be showing one project's estate under
    // another's name.
    m_machines->clear();
    m_estate->setProject(m_projectId);
    refresh();
}

// The query every project-scoped call carries. Empty until the identity has
// arrived, which Core reads as "my default project" — the same thing it did
// before this existed, so a first paint is never worse than it was.
QString OmnuvSession::projectQuery() const
{
    return m_projectId.isEmpty() ? QString()
                                 : QStringLiteral("?project=%1").arg(m_projectId);
}


QString OmnuvSession::projectSettingKey(const QString& coreUrl)
{
    return QStringLiteral("omnuv/projectId/") + OmnuvCredentials::origin(coreUrl);
}

// Not for an address named for this run only: a harness run against the test
// Core must not rewrite the project a person chose on production (H13).
void OmnuvSession::rememberProject()
{
    if (m_coreUrlOverridden || tokenOrigin().isEmpty()) return;
    remember(projectSettingKey(m_coreUrl), m_projectId);
}

void OmnuvSession::remember(const QString& key, const QString& value)
{
    if (!m_fixture) {
        QSettings().setValue(key, value);
    }
}

void OmnuvSession::loadToken()
{
    // A fixture session reads no real credential, ever: see the constructor.
    if (m_fixture) return;
    // The old single-slot token belonged to the address saved beside it, so
    // that is the only origin it may move into.
    const QString savedOrigin = OmnuvCredentials::origin(
        QSettings().value(QStringLiteral("omnuv/coreUrl")).toString());
    m_token = OmnuvCredentials::load(tokenOrigin(), savedOrigin);
}

QString OmnuvSession::tokenOrigin() const
{
    return OmnuvCredentials::origin(m_coreUrl);
}

void OmnuvSession::setCredentialWarning(const QString& warning)
{
    if (m_credentialWarning == warning) return;
    m_credentialWarning = warning;
    if (!warning.isEmpty()) qWarning().noquote() << "omnuv:" << warning;
    emit credentialWarningChanged();
}

void OmnuvSession::saveToken(const QString& token)
{
    setCredentialWarning(m_storeToken(token) ? QString()
        : tr("Signed in for this session, but this device could not save your login. You may need to sign in again after closing the app."));
}

void OmnuvSession::setReadProblem(bool identity, const QString& problem)
{
    auto& previous = identity ? m_identityProblem : m_machineProblem;
    if (previous == problem) return;
    previous = problem;
    if (!problem.isEmpty()) qWarning().noquote() << "omnuv:" << problem;
    emit readProblemChanged();
}

void OmnuvSession::retryReads()
{
    if (!signedIn()) return;
    fetchIdentity();
    refresh(true);
}

void OmnuvSession::setCoreUrl(const QString& url)
{
    QString trimmed = url.trimmed();
    while (trimmed.endsWith(QLatin1Char('/'))) {
        trimmed.chop(1);
    }
    // A field left empty means production, the address nobody has to type.
    if (trimmed.isEmpty()) {
        trimmed = productionCoreUrl();
    }
    if (trimmed == m_coreUrl) {
        return;
    }
    // **Not while a join is on its way (H14, 23 September 2026).** Once the
    // daemon has accepted `enrol-v1` it carries on whatever the window does,
    // so a switch then left this device joining the old Core's network with
    // nobody watching, and the new Core would find it on "another network".
    // A join resolves or times out within the tunnel's deadline, so this
    // waits at most that long. Core-side work — an attempt being created or
    // cleaned up — is scoped to its deployment and may be left behind.
    if (m_tunnel->joinInFlight()) {
        setStatus(tr("This device is joining a network at %1. Switch when it has finished.").arg(m_coreUrl));
        return;
    }
    // H2: a Core the token cannot safely be sent to is refused, not saved.
    if (!OmnuvCredentials::secureCore(trimmed)) {
        setStatus(tr("Use an https:// address. Omnuv will not send your sign-in over plain http."));
        return;
    }

    // **Switching, not signing out (22 September 2026).** This used to call
    // `signOut()`, which deleted the only token there was: moving to the test
    // Core and back cost production's sign-in. Each Core has its own slot now,
    // so the context is dropped, the address changes, and that Core's own
    // sign-in (if there is one) is read. The other Core's is left alone.
    invalidateContext();
    clearPending();
    m_refreshTimer.stop();
    m_token.clear();
    m_identityKnown = false;
    m_coreUrl = trimmed;
    m_coreUrlOverridden = false;
    remember(QStringLiteral("omnuv/coreUrl"), m_coreUrl);
    // That Core's own last choice, checked against its /v1/me as any is.
    if (!m_fixture) m_projectId = QSettings().value(projectSettingKey(m_coreUrl)).toString();
    loadToken();
    emit coreUrlChanged();
    emit signedInChanged();
    setStatus(QString());
    if (signedIn()) {
        m_refreshTimer.start();
        fetchIdentity();
    }
}

void OmnuvSession::setStatus(const QString& text)
{
    if (m_status == text) {
        return;
    }
    // Logged, because it is the one sentence a person reads about what went
    // wrong, and "what did it say" is the first question afterwards.
    if (!text.isEmpty()) {
        qInfo().noquote() << "omnuv: status:" << text;
    }
    m_status = text;
    emit statusChanged();
}

void OmnuvSession::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }
    m_busy = busy;
    emit busyChanged();
}

void OmnuvSession::clearPending()
{
    ++m_authAttempt;
    m_pollPending = false;
    setBusy(false);
    m_pollTimer.stop();
    m_deviceCode.clear();
    m_userCode.clear();
    m_verificationUri.clear();
    emit pendingChanged();
}

QNetworkRequest OmnuvSession::request(const QString& path, bool authenticated) const
{
    return requestAt(m_coreUrl, path, authenticated);
}

QNetworkRequest OmnuvSession::requestAt(const QString& base, const QString& path, bool authenticated) const
{
    QNetworkRequest req(QUrl(base + path));
    omnuv::configureCoreTls(req);
    req.setTransferTimeout(15000);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    // H2b: a redirect is an answer, not an instruction. Qt follows https to
    // https by default and may carry the Authorization header to whatever host
    // the redirect names; Core never redirects an API call, so a 3xx arrives
    // as the error it is.
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    // The last line of H2: whatever set the address, a token never goes out
    // in the clear. The fixture's token is not a credential.
    if (authenticated && (m_fixture || OmnuvCredentials::secureCore(base))) {
        req.setRawHeader("authorization", QStringLiteral("Bearer %1").arg(m_token).toUtf8());
    }
    return req;
}

void OmnuvSession::signIn()
{
    if (m_coreUrl.isEmpty() && !m_insecureCoreUrl.isEmpty()) {
        setStatus(tr("%1 is not an https:// address, so Omnuv will not sign in there. Enter its https:// address.").arg(m_insecureCoreUrl));
        return;
    }

    clearPending();
    const auto attempt = m_authAttempt;
    setBusy(true);
    setStatus(tr("Asking for a code…"));

    // Named so a person can recognise this device in the console's list and
    // revoke the right one.
    const QJsonObject body {
        { QStringLiteral("client"),
          QStringLiteral("Omnuv on %1").arg(QSysInfo::prettyProductName()) }
    };

    QNetworkReply* reply = m_net.post(request(QStringLiteral("/v1/auth/device"), false),
                                      QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, attempt]() {
        reply->deleteLater();
        if (attempt != m_authAttempt) return;
        setBusy(false);

        if (reply->error() != QNetworkReply::NoError) {
            // **What went wrong, in the network library's words (H21).** A
            // name that does not resolve, a certificate that does not verify
            // and a refused connection were one sentence, and each has a
            // different fix.
            setStatus(tr("Could not reach %1: %2").arg(m_coreUrl, reply->errorString()));
            return;
        }

        const QJsonObject o = QJsonDocument::fromJson(reply->readAll()).object();
        m_deviceCode = o[QStringLiteral("device_code")].toString();
        m_userCode = o[QStringLiteral("user_code")].toString();
        m_verificationUri = o[QStringLiteral("verification_uri")].toString();
        if (m_deviceCode.isEmpty()) {
            setStatus(tr("That deployment did not offer a sign-in code."));
            return;
        }

        emit pendingChanged();
        setStatus(tr("Waiting for approval in your browser…"));

        // At the interval the server asked for, not one guessed here, and for
        // as long as the code lives.
        const int lifetime = qBound(0, o[QStringLiteral("expires_in")].toInt(600), INT_MAX / 1000);
        m_codeDeadline.setRemainingTime(qint64(lifetime) * 1000);
        QTimer::singleShot(lifetime * 1000, Qt::PreciseTimer, this, [this, attempt]() {
            if (attempt != m_authAttempt || m_deviceCode.isEmpty()) return;
            clearPending();
            setStatus(tr("The code expired. Try again."));
        });
        m_pollTimer.setInterval(qBound(1, o[QStringLiteral("interval")].toInt(3), INT_MAX / 1000) * 1000);
        m_pollTimer.start();
    });
}

void OmnuvSession::cancelSignIn()
{
    clearPending();
    setStatus(QString());
}

// One request per tick: 202 means still waiting, 200 means approved, anything
// else means this attempt is over.
void OmnuvSession::poll()
{
    if (m_deviceCode.isEmpty()) {
        m_pollTimer.stop();
        return;
    }

    if (m_pollPending) return;
    m_pollPending = true;
    const auto attempt = m_authAttempt;
    const QJsonObject body { { QStringLiteral("device_code"), m_deviceCode } };
    QNetworkReply* reply = m_net.post(request(QStringLiteral("/v1/auth/device/token"), false),
                                      QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, attempt]() {
        reply->deleteLater();
        if (attempt != m_authAttempt) return;
        m_pollPending = false;

        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (code == 202) {
            if (m_codeDeadline.hasExpired()) {
                clearPending();
                setStatus(tr("The code expired. Try again."));
            }
            return;
        }
        if (code != 200) {
            // **Named, because "refused or expired" is three different things
            // and one of them is "we never asked properly".** A poll that dies
            // on a transport error has an HTTP status of 0, which is not a
            // refusal by anybody — and telling those apart from the outside
            // cost a rig cycle and a proxy log on 16 September.
            qWarning("omnuv: sign-in poll: http=%d error=%d %s", code, int(reply->error()),
                     qPrintable(reply->errorString()));
            // **A failure in passing is not an answer (H20).** No answer, or a
            // 5xx, ended the sign-in — after the person may already have
            // approved it, with the console telling them the application can
            // finish now. It is polled again until the code expires; only
            // Core saying no (a 4xx) ends it.
            if ((code == 0 || code >= 500) && !m_codeDeadline.hasExpired()) {
                setStatus(tr("Omnuv is not answering right now; still waiting for your approval…"));
                return;
            }
            // **Core's own reason (H23).** Refused, expired and already used
            // are three answers, and its 400 says which.
            const auto said = QJsonDocument::fromJson(reply->readAll()).object()
                                  .value(QStringLiteral("error")).toString().trimmed();
            clearPending();
            if (code == 0 || code >= 500)
                setStatus(tr("The code expired while Omnuv was not answering. Try again."));
            else if (!said.isEmpty())
                setStatus(tr("That sign-in did not complete: %1. Try again.").arg(said));
            else
                setStatus(tr("That sign-in was refused or expired. Try again."));
            return;
        }

        const QJsonObject o = QJsonDocument::fromJson(reply->readAll()).object();
        const QString token = o[QStringLiteral("token")].toString();
        if (token.isEmpty()) {
            clearPending();
            setStatus(tr("That code was already used. Try again."));
            return;
        }

        acceptToken(token);
    });
}

// A token in hand, however it was got: the code the browser approved, or the
// account's password typed here. Everything after that is one path.
void OmnuvSession::acceptToken(const QString& token)
{
    invalidateContext();
    m_token = token;
    // **A device that holds a token remembers the deployment it holds it
    // for.** The address is otherwise persisted only by `setCoreUrl()` —
    // which is a person typing it into the window — so a device signed in
    // from a shell, where the address came from `OMNUV_CORE_URL`, forgot
    // it the moment that process ended. The next run built its requests
    // against an empty base, and `QNetworkAccessManager` failed them
    // locally: nothing reached the network, and the client reported
    // "Could not find your network" for an address it no longer had.
    // Found on the rig on 16 September, by an access log that showed the
    // request had never been made. Not for an address named for this run
    // only: see setCoreUrlOverride.
    //
    // **The address first, and on disk, then the token (H15).** In the
    // other order a crash between the two left the new Core's token in
    // its slot and the old Core's address saved, and the next launch
    // opened the old Core. This way round the worst case is the new
    // address with no token yet, which asks for a sign-in: what it is.
    if (!m_coreUrlOverridden && !m_fixture) {
        remember(QStringLiteral("omnuv/coreUrl"), m_coreUrl);
        QSettings().sync();
    }
    saveToken(token);

    clearPending();
    emit signedInChanged();
    setStatus(QString());

    m_refreshTimer.start();
    fetchIdentity();
}

void OmnuvSession::signInWithPassword(const QString& email, const QString& password)
{
    if (m_coreUrl.isEmpty() && !m_insecureCoreUrl.isEmpty()) {
        setStatus(tr("%1 is not an https:// address, so Omnuv will not sign in there. Enter its https:// address.").arg(m_insecureCoreUrl));
        return;
    }
    if (m_busy) return;
    if (email.trimmed().isEmpty() || password.isEmpty()) {
        setStatus(tr("Enter your email and password."));
        return;
    }
    clearPending();
    setBusy(true);
    setStatus(tr("Signing in…"));
    const auto context = m_context;
    const QJsonObject body{
        {QStringLiteral("email"), email.trimmed()},
        {QStringLiteral("password"), password},
        // Named as the browser exchange names it, so the console's list of
        // signed-in devices reads the same whichever way it was done.
        {QStringLiteral("client"), QStringLiteral("Omnuv on %1").arg(QSysInfo::prettyProductName())},
    };
    QNetworkReply* reply = m_net.post(request(QStringLiteral("/v1/auth/device/password"), false),
                                      QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, context]() {
        reply->deleteLater();
        setBusy(false);
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto o = QJsonDocument::fromJson(reply->readAll()).object();
        const auto token = o.value(QStringLiteral("token")).toString();
        if (code == 200 && !token.isEmpty()) {
            acceptToken(token);
            return;
        }
        // Core's words for a closed account and for too many tries; one
        // sentence for a wrong password or an unknown address, which Core
        // answers alike on purpose.
        const auto said = o.value(QStringLiteral("error")).toString().trimmed();
        if (code == 401)
            setStatus(tr("That email and password do not match."));
        else if (code == 0 || code >= 500)
            setStatus(tr("Omnuv could not be reached. Check your connection and try again."));
        else if (!said.isEmpty())
            setStatus(tr("Omnuv did not sign you in: %1.").arg(said));
        else
            setStatus(tr("Omnuv did not sign you in (%1).").arg(code));
    });
}

// **One Core, one address (H12, 23 September 2026).** The same Core answers
// as api.omnuv.com, console.omnuv.com and the bare domain, and this app keeps a
// sign-in and a network membership per address — so a person who typed the
// console's address had a second sign-in, and a device enrolled under one
// spelling was on "another network" under the next, and was asked to move.
//
// Core names its own address in /v1/me. The session moves there only when it
// is proved to be the same place: this token answers there, for this account.
// A name that does not answer, or answers for someone else, changes nothing —
// so a malicious server can at most point the app at a Core where its own
// token is worthless. Never under an address named for one run, never during
// a join, and never away from a membership made under the current address:
// that device stays where it is rather than being asked to move.
void OmnuvSession::considerCanonicalCore(const QString& named)
{
    if (named.isEmpty() || m_coreUrlOverridden || m_canonicalProbe) return;
    const QString canonical = OmnuvCredentials::origin(named);
    if (canonical.isEmpty() || canonical == tokenOrigin() || !OmnuvCredentials::secureCore(canonical)) return;
    if (m_tunnel->joinInFlight()) return;
    const auto member = m_tunnel->membership();
    if (!member.isEmpty() && member.value(QStringLiteral("core_url")).toString() != canonical) return;
    m_canonicalProbe = true;
    const auto context = m_context;
    const auto account = m_accountId;
    QNetworkReply* reply = m_net.get(requestAt(canonical, QStringLiteral("/v1/me"), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, context, account, canonical]() {
        reply->deleteLater();
        m_canonicalProbe = false;
        if (context != m_context || account != m_accountId || m_tunnel->joinInFlight()) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto there = QJsonDocument::fromJson(reply->readAll()).object().value(QStringLiteral("user_id")).toString();
        if (code != 200 || there.isEmpty() || there != account) {
            qInfo().noquote() << "omnuv: staying at" << m_coreUrl << "- its own address" << canonical << "answered" << code;
            return;
        }
        const QString was = m_coreUrl;
        m_coreUrl = canonical;
        saveToken(m_token);
        remember(QStringLiteral("omnuv/coreUrl"), m_coreUrl);
        updateNetworkScope();
        emit coreUrlChanged();
        setStatus(tr("Using %1, this Omnuv's own address, instead of %2.").arg(canonical, was));
    });
}

void OmnuvSession::invalidateContext()
{
    m_tunnel->clearOperationError();
    setCredentialWarning(QString());
    setReadProblem(true, QString());
    setReadProblem(false, QString());
    finishPairing();
    if (m_tunnel->busy()) m_tunnel->giveUp(tr("Network enrollment was cancelled because the account or project changed."));
    ++m_context;
    emit connectionContextChanged();
    ++m_identityRequest;
    ++m_machineRequest;
    m_identityPending = false;
    m_identityKnown = false;
    m_accountEmail.clear();
    m_accountId.clear();
    updateNetworkScope();
    m_projectNames.clear();
    m_projectIds.clear();
    m_machines->clear();
    m_estate->clear();
    emit projectsChanged();
}

// **Off the buyer's network when the person signs out (BUYER-13).** Signing
// out, or having access taken back, left this device a peer of the project's
// private network: the tunnel stayed up and anyone at the keyboard could still
// reach the buyer's machines without being signed in. The only caller of
// `stopMembership` was enrollment cleanup.
//
// The device is removed at Core when Core can still be asked — the token is
// needed for that, so this runs before it is dropped — and the membership is
// stopped here always, without waiting: signing out on this device never
// depends on the network.
void OmnuvSession::leaveNetwork(bool askCore)
{
    const auto membership = m_tunnel->membership();
    if (membership.isEmpty()) return;
    const auto network = membership.value("network_id").toString();
    const auto device = membership.value("device_id").toString();
    if (askCore && !m_token.isEmpty() && !m_fixture && OmnuvCredentials::secureCore(m_coreUrl)
        && !network.isEmpty() && !device.isEmpty()) {
        auto reply = m_net.deleteResource(request(QStringLiteral("/v1/networks/%1/devices/%2").arg(network, device), true));
        connect(reply, &QNetworkReply::finished, reply, [reply]() {
            reply->deleteLater();
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (code == 204 || code == 404) qInfo("omnuv: this device was removed from its network at Core");
            else qWarning().noquote() << "omnuv: Core did not remove this device from its network:" << code << reply->errorString();
        });
    }
    m_tunnel->stopMembership(membership);
}

void OmnuvSession::signOut()
{
    // **Revoked at Core, not only forgotten here (H5, 22 September 2026).**
    // Deleting the token locally left it valid at Core, with no expiry, so any
    // copy of it still worked. Asked before the token is dropped, and not
    // waited for: signing out on this device never depends on the network.
    // A fixture's token is not a credential, and no request goes to a fixture.
    // The network first, while the token that can ask Core still exists.
    leaveNetwork(true);
    QNetworkReply* revocation = (!m_token.isEmpty() && !m_fixture && OmnuvCredentials::secureCore(m_coreUrl))
        ? m_net.deleteResource(request(QStringLiteral("/v1/devices/tokens/current"), true))
        : nullptr;
    invalidateContext();
    // Both the credential store and any file an older version left behind.
    // Signing out must not leave a token anywhere.
    if (!m_clearToken()) {
        setCredentialWarning(tr("The saved sign-in could not be removed. It may return when you reopen the app. Revoke this device in the console and retry signing out."));
    }
    m_token.clear();
    m_identityKnown = false;
    m_refreshTimer.stop();
    m_machines->clear();
    m_estate->clear();
    clearPending();
    emit signedInChanged();
    setStatus(revocation ? tr("Signing out…")
                         : tr("Signed out on this device. Revoke it in the console to take the access back for good."));
    if (!revocation) return;
    const auto context = m_context;
    connect(revocation, &QNetworkReply::finished, this, [this, revocation, context]() {
        revocation->deleteLater();
        const int code = revocation->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // 401: already not a token, which is the outcome asked for.
        const bool revoked = code == 204 || code == 401;
        if (revoked) qInfo("omnuv: the token was revoked at Core");
        else qWarning().noquote() << "omnuv: Core did not revoke the token:" << code << revocation->errorString();
        // A later sign-in has its own status; this one is no longer news.
        if (context != m_context || signedIn()) return;
        setStatus(revoked
            ? tr("Signed out. This device's access was revoked.")
            : tr("Signed out on this device, but Omnuv could not revoke its access. Revoke it in the console, under your account's applications."));
    });
}

// Revoked in the console, or expired. Say so and stop pretending to be
// signed in, rather than retrying a token that is dead.
void OmnuvSession::accessTakenBack()
{
    // The token is dead, so Core cannot be asked; the membership still stops.
    leaveNetwork(false);
    invalidateContext();
    clearPending();
    if (!m_clearToken()) {
        setCredentialWarning(tr("The expired or revoked sign-in could not be removed from this device. Retry signing out to remove the saved copy."));
    }
    m_token.clear();
    m_identityKnown = false;
    m_refreshTimer.stop();
    m_machines->clear();
    m_estate->clear();
    emit signedInChanged();
    setStatus(tr("This device's access was taken back. Sign in again."));
}

void OmnuvSession::refresh(bool everything)
{
    if (!signedIn()) {
        return;
    }

    // **Who, before what.** Every read below names a project, and a request
    // made before `/v1/me` has answered names none — which Core reads as the
    // default project, and which for an organization with no project is a
    // 404. So the identity comes first, and is asked again on every tick
    // until it arrives: a `/v1/me` that failed once must not leave the window
    // empty for good.
    if (!m_identityKnown) {
        fetchIdentity();
        return;
    }

    // Also observe the service while the window is closed. A hidden view
    // does not poll, and its last observation could predate a new enrollment.
    m_membershipCheckDue = true;
    m_tunnel->poll();
    registerStreamCertificate();

    // The estate follows the same tick, and only while somebody can see it:
    // the tray reads machines and nothing else. Before the project check,
    // because the organization's own reads need no project.
    if (m_windowVisible) {
        m_estate->refresh(everything);
    }

    // **No project, nothing to ask.** Core answers a project-scoped read for
    // an organization with none with 404, which used to arrive here as
    // "could not reach" about a server that had answered. Asked again when a
    // person refreshes or opens the window, because signing in to the console
    // is what creates a new workspace and this is how the window notices.
    if (noProject()) {
        if (everything) {
            fetchIdentity();
        }
        return;
    }

    const auto context = m_context;
    const auto sequence = ++m_machineRequest;
    QNetworkReply* reply = m_net.get(request(QStringLiteral("/v1/instances") + projectQuery(), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, context, sequence]() {
        reply->deleteLater();
        if (context != m_context || sequence != m_machineRequest) return;

        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // **Only a 401 means the token is gone (H22).** A 403 is Core refusing
        // this request — a policy, a fenced project — with the token still
        // good, and it signed the person out. It is shown below, in Core's
        // words, like any other refusal.
        if (code == 401) {
            accessTakenBack();
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            // Core's sentence when Core answered; "could not reach" only when
            // nothing did. The two send a person to different places.
            const QString said = QJsonDocument::fromJson(reply->readAll()).object()
                                     .value(QStringLiteral("error")).toString().trimmed();
            setReadProblem(false, code == 0 ? tr("Could not reach %1.").arg(m_coreUrl)
                      : !said.isEmpty() ? tr("Omnuv could not list the machines: %1").arg(said)
                      : tr("Omnuv could not list the machines just now."));
            return;
        }

        QJsonParseError parsed;
        const auto doc = QJsonDocument::fromJson(reply->readAll(), &parsed);
        if (parsed.error != QJsonParseError::NoError || !validMachines(doc)) {
            setReadProblem(false, tr("Omnuv returned a machine list this version cannot read. Your previous machine view has been kept."));
            return;
        }
        const QJsonArray machines = doc.array();
        m_machines->replace(machines);
        setReadProblem(false, QString());
        setStatus(QString());

        // Logged because a person reporting "it says I have no machines" needs
        // this line to tell an empty account from a request that never arrived.
        // **What was asked for, not only what came back.** An empty list and a
        // query naming the wrong project produce the same count, and on
        // 16 September that cost three rounds of diagnosis on a machine that
        // was up the whole time: the client said `0 machine(s)` and nothing
        // said which project it had asked about, or how many it knew of.
        qInfo() << "omnuv: signed in," << machines.count() << "machine(s), project"
                << (m_projectId.isEmpty() ? QStringLiteral("(default)") : m_projectId)
                << "of" << m_projectIds.count();
    });
}

// An ordinary machine is reached with ssh, and every desktop starts a terminal
// its own way. Try the ones that exist, take the first that starts, and tell
// the caller if none did.
// **The names come from Core, so they are checked before any program sees
// them.** On Windows they reached `cmd /c start`, where `&` or `|` in a
// machine's name would run a command; on every platform a name starting with
// `-` reached ssh as an option, and `-oProxyCommand=` runs one. The same rules
// the omnuv:// handlers apply: a DNS name, and a login name.
bool OmnuvSession::sshTargetIsSafe(const QString& host, const QString& user)
{
    static const QRegularExpression label(QStringLiteral(
        "^[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?(?:\\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*\\z"));
    static const QRegularExpression login(QStringLiteral("^[A-Za-z_][A-Za-z0-9_.-]{0,31}\\z"));
    if (host.size() > 253 || !label.match(host).hasMatch()) return false;
    return user.isEmpty() || login.match(user).hasMatch();
}

QString OmnuvSession::hostKeyAlias(const MachineModel* machines, const QString& host)
{
    QString alias;
    for (int row = 0; row < machines->rowCount(); row++) {
        if (machines->hostAt(row).compare(host, Qt::CaseInsensitive) != 0) continue;
        const auto id = machines->idAt(row);
        if (!alias.isEmpty() || id != id.trimmed() || !MachineModel::isInstanceId(id)) return {};
        alias = QStringLiteral("-oHostKeyAlias=omnuv-%1").arg(id);
    }
    return alias;
}

QString OmnuvSession::sshCommand(const QString& host, const QString& user) const
{
    if (!sshTargetIsSafe(host, user)) return {};
    const auto alias = hostKeyAlias(m_machines, host);
    if (alias.isEmpty()) return {};
    const auto target = user.isEmpty() ? host : user + QLatin1Char('@') + host;
    return QStringLiteral("ssh %1 %2").arg(alias, target);
}

bool OmnuvSession::openTerminal(const QString& host, const QString& user)
{
    if (!sshTargetIsSafe(host, user)) {
        qWarning().noquote() << "omnuv: not opening ssh to a name that is not a machine's:" << user << host;
        return false;
    }
    const QString target = user.isEmpty() ? host : (user + QLatin1Char('@') + host);
    // **The machine's key is remembered by the machine, not by its name** (30
    // September 2026: a gaming machine re-deployed under the same private name
    // had a new host key, and ssh refused it as "REMOTE HOST IDENTIFICATION HAS
    // CHANGED"). A name is reused by every re-deploy; the machine's id is not,
    // so a new machine starts a fresh entry and a changed key on the *same*
    // machine still warns, as it should. The id is a uuid, so it is safe on a
    // command line.
    // **No alias, no ssh** (the assets-by-id audit, 3 October 2026): without
    // the machine's id the key fell back to being remembered by the name,
    // which the next machine made under it inherits. Every caller opens a
    // machine from this list, so a host it does not hold is refused.
    const QString alias = hostKeyAlias(m_machines, host);
    if (alias.isEmpty()) {
        qWarning().noquote() << "omnuv: not opening ssh to a host this list does not hold:" << host;
        return false;
    }

    return launchTerminal(target, alias);
}

// The terminal itself, for `openTerminal` and for an omnuv://ssh link, which
// carries the machine's id for its host key (deeplink.cpp). `target` and
// `alias` have passed the same checks on either path.
bool OmnuvSession::launchTerminal(const QString& target, const QString& alias)
{
#if defined(Q_OS_WIN)
    // Windows has had OpenSSH since 2018, and `start` gives it its own window.
    // **A failure stays on screen.** `start ssh <target>` closed the window
    // the moment ssh exited, so a name that did not resolve (this device not
    // yet on the project network) flashed and vanished with its reason. ssh
    // runs under its own `cmd /c` now, and `pause`s when it fails. Native
    // arguments, because cmd's quoting is its own and `start` reads the first
    // quoted word as the window's title; `target` passed `sshTargetIsSafe`,
    // so it holds no character cmd treats specially.
    QProcess terminal;
    terminal.setProgram(QStringLiteral("cmd.exe"));
    terminal.setNativeArguments(
        QStringLiteral("/c start \"Omnuv - %1\" cmd /c \"ssh %2 %1 || pause\"").arg(target, alias));
    return terminal.startDetached();
#elif defined(Q_OS_DARWIN)
    // Terminal.app registers itself for ssh:// URLs, so this is the one
    // platform where the system already knows the answer.
    // Terminal.app opens ssh:// URLs, but a URL carries no ssh options, so
    // the command goes to Terminal through AppleScript instead. Both halves
    // passed sshTargetIsSafe or the uuid match, so neither holds a quote.
    if (!alias.isEmpty()) {
        return QProcess::startDetached(QStringLiteral("osascript"), {
            QStringLiteral("-e"), QStringLiteral("tell application \"Terminal\" to do script \"ssh %1 %2\"").arg(alias, target),
            QStringLiteral("-e"), QStringLiteral("tell application \"Terminal\" to activate") });
    }
    return QDesktopServices::openUrl(QUrl(QStringLiteral("ssh://") + target));
#else
    // Debian's alternatives symlink first, since it is whatever the person
    // actually chose; the rest are the terminals that are usually installed.
    const QVector<QPair<QString, QStringList>> candidates {
        { QStringLiteral("x-terminal-emulator"), { QStringLiteral("-e") } },
        { QStringLiteral("gnome-terminal"),      { QStringLiteral("--") } },
        { QStringLiteral("konsole"),             { QStringLiteral("-e") } },
        { QStringLiteral("xfce4-terminal"),      { QStringLiteral("-x") } },
        { QStringLiteral("kitty"),               {} },
        { QStringLiteral("alacritty"),           { QStringLiteral("-e") } },
        { QStringLiteral("xterm"),               { QStringLiteral("-e") } },
    };

    for (const auto& candidate : candidates) {
        if (QStandardPaths::findExecutable(candidate.first).isEmpty()) {
            continue;
        }
        QStringList args = candidate.second;
        args << QStringLiteral("ssh");
        if (!alias.isEmpty()) args << alias;
        args << target;
        if (QProcess::startDetached(candidate.first, args)) {
            return true;
        }
    }
    return false;
#endif
}

// Core's network device list is complete and excludes revoked devices. Only a
// successful, readable list can establish absence. The service compares the
// captured revision under its own lock before stopping that specific peer.
void OmnuvSession::reconcileNetworkMembership()
{
    if (m_membershipReadPending || m_tunnel->busy() || !m_tunnel->connected()
        || !m_tunnel->membershipVerified() || !m_tunnel->membershipMatches(networkScope())) return;
    const auto member = m_tunnel->membership();
    const auto revision = m_tunnel->membershipRevision();
    const auto context = m_context, operation = m_enrollmentRequest;
    const auto network = QUrl::toPercentEncoding(member.value("network_id").toString());
    auto reply = m_net.get(request(QStringLiteral("/v1/networks/%1/devices").arg(QString::fromLatin1(network)), true));
    m_membershipReadPending = true;
    connect(reply, &QNetworkReply::finished, this, [this, reply, member, revision, context, operation]() {
        reply->deleteLater();
        m_membershipReadPending = false;
        if (context != m_context || operation != m_enrollmentRequest || m_tunnel->busy()) return;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError || status != 200) {
            qWarning() << "omnuv: could not verify network membership:" << status << reply->errorString();
            return;
        }
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(reply->readAll(), &error);
        if (!document.isArray()) {
            qWarning() << "omnuv: expected a network device list:" << error.errorString();
            return;
        }
        for (const auto row : document.array()) {
            if (!nonemptyString(row.toObject(), "id")) {
                qWarning() << "omnuv: network device list contains an entry without an id";
                return;
            }
            if (row.toObject().value("id") == member.value("device_id")) return;
        }
        if (m_tunnel->stopMembership(member, revision))
            m_tunnel->giveUp(tr("Omnuv no longer lists this device on its network. Its tunnel was stopped."));
    });
}

QJsonObject OmnuvSession::networkScope() const
{
    if (!signedIn() || !m_identityKnown || m_accountId.isEmpty() || m_projectId.isEmpty()) return {};
    // One definition of a Core's identity, shared with the token's slot.
    return {{"core_url", tokenOrigin()}, {"account_id", m_accountId}, {"project_id", m_projectId}};
}

void OmnuvSession::updateNetworkScope()
{
    const auto scope = networkScope();
    if (scope == m_networkScope) return;
    m_networkScope = scope;
    ++m_enrollmentRequest;
    m_networkMovePrompt.clear(); m_networkMoveRevision.clear(); m_authorizedMoveRevision.clear();
    m_tunnel->setScope(scope);
    emit enrollmentChanged();
}

QJsonObject OmnuvSession::pendingEnrollment() const
{
    const auto scope = networkScope();
    if (scope.isEmpty()) return {};
    const auto records = m_enrollmentJournal.records();
    for (const auto& value : records) {
        const auto record = value.toObject(), membership = record.value("membership").toObject();
        if (record.value("cleanup_done").toBool()) continue;
        bool matches = true;
        for (auto it = scope.begin(); it != scope.end(); ++it)
            if (it.value() != membership.value(it.key())) matches = false;
        if (matches) return record;
    }
    return {};
}

QString OmnuvSession::enrollmentRecovery() const
{
    const auto record = pendingEnrollment();
    if (record.isEmpty()) return {};
    const auto membership = record.value("membership").toObject();
    return tr("Enrollment %1 is saved for this project. Retry reuses this attempt. If its key was already issued, revoke it before starting again. Closing the app keeps these recovery details.")
        .arg(membership.value("device_id").toString())
        + (record.value("unexpected_device_id").toString().isEmpty() ? QString()
            : tr(" An older server also returned device %1; cleanup must remove that device.").arg(record.value("unexpected_device_id").toString()));
}

void OmnuvSession::observeEnrollment()
{
    if (m_observingEnrollment || !m_tunnel->connected()) return;
    m_observingEnrollment = true;
    const auto record = pendingEnrollment();
    const auto membership = record.value("membership").toObject();
    if (!record.isEmpty() && record.value("unexpected_device_id").toString().isEmpty()
        && m_tunnel->membership() == membership) {
        if (!m_enrollmentJournal.remove(OmnuvEnrollmentJournal::key(membership)))
            m_tunnel->giveUp(tr("The network joined, but its recovery record could not be cleared. Retry after fixing local settings storage."));
        emit enrollmentChanged();
    }
    m_observingEnrollment = false;
}

void OmnuvSession::confirmNetworkMove()
{
    if (m_networkMovePrompt.isEmpty() || m_networkMoveContext != m_context) return;
    m_authorizedMoveRevision = m_networkMoveRevision;
    m_networkMovePrompt.clear();
    emit enrollmentChanged();
    m_tunnel->join();
}

void OmnuvSession::cancelNetworkMove()
{
    m_networkMovePrompt.clear(); m_networkMoveRevision.clear(); m_authorizedMoveRevision.clear();
    emit enrollmentChanged();
}

void OmnuvSession::revokePendingEnrollment()
{
    if (m_cleanupInFlight) return;
    const auto record = pendingEnrollment();
    if (record.isEmpty()) return;
    const auto membership = record.value("membership").toObject();
    const auto key = OmnuvEnrollmentJournal::key(membership);
    ++m_enrollmentRequest; // A late successful POST must never start a cancelled enrollment.
    const auto context = m_context;
    m_cleanupInFlight = true;
    emit enrollmentChanged();
    m_tunnel->beginOperation(tr("Revoking this enrollment…"));
    auto reply = m_net.deleteResource(request(QStringLiteral("/v1/networks/%1/devices/%2")
        .arg(membership.value("network_id").toString(), membership.value("device_id").toString()), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, record, membership, key, context]() mutable {
        reply->deleteLater();
        m_cleanupInFlight = false;
        emit enrollmentChanged();
        const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto cause = QJsonDocument::fromJson(reply->readAll()).object().value("error").toString();
        if (reply->error() != QNetworkReply::NoError || code != 204) {
            if (context == m_context) m_tunnel->giveUp(tr("Enrollment cleanup is not confirmed (HTTP %1): %2. The saved attempt has been kept; update the server if this operation is unsupported.")
                .arg(code).arg(cause.isEmpty() ? reply->errorString() : cause));
            return;
        }
        if (context != m_context) return; // retry cleanup in the original account/deployment
        // A cancellation fence is now durable at Core, including when DELETE
        // arrived before the original create. Stop only that exact membership.
        if (!m_tunnel->stopMembership(membership)) return;
        const auto unexpected = record.value("unexpected_device_id").toString();
        if (!unexpected.isEmpty()) {
            auto old = m_net.deleteResource(request(QStringLiteral("/v1/devices/%1").arg(unexpected), true));
            connect(old, &QNetworkReply::finished, this, [this, old, record, key, context]() mutable {
                old->deleteLater();
                if (old->error() != QNetworkReply::NoError) {
                    if (context == m_context) m_tunnel->giveUp(tr("The older server's extra device could not be revoked. Recovery details have been kept."));
                    return;
                }
                auto done = record; done["cleanup_done"] = true;
                if (!m_enrollmentJournal.put(key, done)) {
                    if (context == m_context) m_tunnel->giveUp(tr("Cleanup succeeded, but could not be saved locally. Retry cleanup."));
                } else if (context == m_context) m_tunnel->giveUp(tr("Enrollment revoked. Join this device to start a new attempt."));
                emit enrollmentChanged();
            });
            return;
        }
        auto done = record; done["cleanup_done"] = true;
        if (!m_enrollmentJournal.put(key, done)) {
            if (context == m_context) m_tunnel->giveUp(tr("Cleanup succeeded, but could not be saved locally. Retry cleanup."));
        } else if (context == m_context) m_tunnel->giveUp(tr("Enrollment revoked. Join this device to start a new attempt."));
        emit enrollmentChanged();
    });
}

// Establish the scope before either resuming an identity or creating a key.
// **Not running is not out of date (H25).** Join said "update the network
// service" whenever the membership could not be read, and the usual reason is
// that nothing answered at all: the service is stopped, and updating it is the
// wrong remedy. Nothing answering and an answer this version cannot read are
// told apart, and each names what to do.
QString OmnuvSession::tunnelServiceProblem(const QString& consequence) const
{
    if (!m_tunnel->serviceAnswered()) {
#ifdef Q_OS_WIN
        return tr("The Omnuv network service (OnvTunnel) is not running. Start it from Services, or reinstall Omnuv, then join again. %1").arg(consequence);
#else
        return tr("The Omnuv network service is not running. Start Omnuv again, then join again. %1").arg(consequence);
#endif
    }
    return tr("Update the Omnuv network service before joining: this version cannot read its answer. %1").arg(consequence);
}

void OmnuvSession::fetchDeviceKey()
{
    if (!signedIn()) {
        m_tunnel->giveUp(tr("Sign in first, so this device can be added to your network.")); return;
    }
    if (!m_identityKnown || m_projectId.isEmpty()) {
        m_tunnel->giveUp(tr("Choose a project before joining this device to its network.")); return;
    }
    if (m_accountId.isEmpty()) {
        m_tunnel->giveUp(tr("Your server did not provide a stable account identity. Update it before enrolling this device.")); return;
    }
    const auto scope = networkScope();
    m_tunnel->setScope(scope);
    if (!m_tunnel->readMembership()) {
        m_tunnel->giveUp(tunnelServiceProblem(tr("Its existing identity has been kept."))); return;
    }
    bool valid;
    m_enrollmentJournal.records(&valid);
    if (!valid) {
        m_tunnel->giveUp(tr("Saved enrollment recovery details could not be read. Repair local settings before starting another attempt.")); return;
    }
    const auto context = m_context, operation = ++m_enrollmentRequest;
    const QString project = m_projectId;
    auto reply = m_net.get(request(QStringLiteral("/v1/networks") + projectQuery(), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, context, operation, project, scope]() {
        reply->deleteLater();
        if (context != m_context || operation != m_enrollmentRequest || project != m_projectId) return;
        const auto bytes = reply->readAll();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError) {
            const auto cause = QJsonDocument::fromJson(bytes).object().value("error").toString().trimmed();
            const auto problem = code == 0 ? tr("Could not reach Omnuv to read your network: %1").arg(reply->errorString())
                : tr("Omnuv could not read your network (HTTP %1): %2").arg(code).arg(cause.isEmpty() ? reply->errorString() : cause);
            if (code == 401) { accessTakenBack(); setStatus(tr("Sign in again. %1").arg(problem)); }
            m_tunnel->giveUp(problem); return;
        }
        QJsonParseError parsed;
        const auto document = QJsonDocument::fromJson(bytes, &parsed);
        const auto networks = document.array();
        if (parsed.error != QJsonParseError::NoError || !document.isArray()
            || (!networks.isEmpty() && (!networks.first().isObject() || !nonemptyString(networks.first().toObject(), "id")))) {
            m_tunnel->giveUp(tr("Omnuv returned network details this version cannot read.")); return;
        }
        if (networks.isEmpty()) {
            m_tunnel->giveUp(tr("This project's network is not ready yet. Try joining again after it is ready.")); return;
        }
        auto target = scope;
        target["network_id"] = networks.first().toObject().value("id");
        const auto journalKey = OmnuvEnrollmentJournal::key(target);
        const auto previous = m_enrollmentJournal.records().value(journalKey).toObject();
        const auto previousMembership = previous.value("membership").toObject();
        if (!m_tunnel->readMembership()) {
            m_tunnel->giveUp(tunnelServiceProblem(tr("No enrollment was created."))); return;
        }
        const auto current = m_tunnel->membership();
        const bool previouslyRevoked = previous.value("cleanup_done").toBool()
            && current == previousMembership;
        if (m_tunnel->membershipMatches(target) && !previouslyRevoked) {
            if (!m_tunnel->membershipVerified()) {
                m_tunnel->giveUp(tr("This enrollment has not completed. Its saved attempt must be recovered or revoked before creating another.")); return;
            }
            m_tunnel->resumeMembership(current);
            if (!m_tunnel->operationError().isEmpty() && previous.isEmpty()) {
                m_enrollmentJournal.put(journalKey, {{"membership", current}});
                emit enrollmentChanged();
            }
            return;
        }
        const auto revision = m_tunnel->membershipRevision();
        if ((m_tunnel->hasIdentity() || !current.isEmpty()) && !previouslyRevoked
            && m_authorizedMoveRevision != revision) {
            qInfo().noquote() << "omnuv: network move asked" << (m_authorizedMoveRevision.isEmpty()
                ? QStringLiteral("for the first time") : QStringLiteral("again: the identity changed after its confirmation"));
            m_networkMoveRevision = revision; m_networkMoveContext = m_context;
            m_networkMovePrompt = tr("Move this device to %1 at %2? This disconnects its current network. Before confirming, revoke the old device in its original console. Current membership: %3. The current identity is kept if you cancel.")
                .arg(projectName(), m_coreUrl, current.isEmpty() ? tr("unverified; its original account must identify it")
                    : tr("device %1, project %2, account %3 at %4").arg(current.value("device_id").toString(), current.value("project_id").toString(), current.value("account_id").toString(), current.value("core_url").toString()));
            m_tunnel->giveUp(tr("Confirm the network move after revoking the old membership."));
            emit enrollmentChanged(); return;
        }
        if (!pendingEnrollment().isEmpty()
            && pendingEnrollment().value("membership").toObject().value("network_id") != target.value("network_id")) {
            m_tunnel->giveUp(tr("Recover or revoke the saved enrollment for this project's previous network first.")); return;
        }
        QJsonObject record;
        if (!m_enrollmentJournal.reserve(target, &record)) {
            qWarning().noquote() << "omnuv: enrollment journal:" << m_enrollmentJournal.error();
            m_tunnel->giveUp(tr("The enrollment attempt could not be saved: %1. No device was created.").arg(m_enrollmentJournal.error())); return;
        }
        const auto membership = record.value("membership").toObject();
        const auto attempt = membership.value("device_id").toString();
        if (!record.value("unexpected_device_id").toString().isEmpty()) {
            m_tunnel->giveUp(tr("An older server returned a different enrollment ID. Revoke the saved attempt before retrying.")); return;
        }
        emit enrollmentChanged();
        const QJsonObject body {{"name", QSysInfo::machineHostName()}, {"attempt_id", attempt}};
        auto add = m_net.post(request(QStringLiteral("/v1/networks/%1/devices").arg(target.value("network_id").toString()), true),
            QJsonDocument(body).toJson(QJsonDocument::Compact));
        connect(add, &QNetworkReply::finished, this, [this, add, context, operation, project, membership, attempt, journalKey, record, revision]() mutable {
            add->deleteLater();
            const auto bytes = add->readAll();
            const auto document = QJsonDocument::fromJson(bytes);
            const auto o = document.object();
            const auto returnedId = o.value("id").toString();
            // Even an obsolete response may identify an old server's side effect.
            // Keep that ID for cleanup without using its secret or new context.
            if (!returnedId.isEmpty() && returnedId != attempt) {
                auto updated = record; updated["unexpected_device_id"] = returnedId;
                if (!m_enrollmentJournal.put(journalKey, updated))
                    qWarning().noquote() << "omnuv: enrollment cleanup ID could not be saved:" << returnedId;
                emit enrollmentChanged();
            }
            if (context != m_context || operation != m_enrollmentRequest || project != m_projectId) return;
            const int code = add->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (add->error() != QNetworkReply::NoError) {
                const auto cause = o.value("error").toString().trimmed();
                const auto problem = code == 0 ? tr("Could not reach Omnuv to add this device: %1").arg(add->errorString())
                    : tr("Omnuv could not add this device (HTTP %1): %2").arg(code).arg(cause.isEmpty() ? add->errorString() : cause);
                if (code == 401) { accessTakenBack(); setStatus(tr("Sign in again. %1").arg(problem)); }
                m_tunnel->giveUp(problem + tr(" Recovery attempt: %1.").arg(attempt)); return;
            }
            if (returnedId != attempt) {
                m_tunnel->giveUp(tr("This server does not support recoverable enrollment. Expected device %1; returned %2. The current network identity was kept. Revoke the saved enrollment before updating and retrying.")
                    .arg(attempt, returnedId.isEmpty() ? tr("no device ID") : returnedId)); return;
            }
            if (!document.isObject() || !nonemptyString(o, "setup_key") || !nonemptyString(o, "command")) {
                m_tunnel->giveUp(tr("Omnuv returned enrollment details this version cannot read. Revoke the saved enrollment before trying again.")); return;
            }
            // Core's own field where it sends one; parsed out of the command
            // only for a Core from before 23 September 2026.
            const auto command = o.value("command").toString();
            const auto url = nonemptyString(o, "management_url") ? o.value("management_url").toString()
                : command.section(QStringLiteral("--management-url "), 1, 1).section(QLatin1Char(' '), 0, 0);
            const QUrl management(url);
            // The daemon's rule (membership.go `origin`): https, or http to
            // this machine alone. Any http used to pass here and be refused
            // by the daemon, after the key had already been spent.
            if (!management.isValid() || management.host().isEmpty()
                || !OmnuvCredentials::secureCore(url)) {
                m_tunnel->giveUp(tr("Your network did not provide a usable address to join. Revoke the saved enrollment before trying again.")); return;
            }
            m_authorizedMoveRevision.clear();
            m_tunnel->enrolMembership(url, o.value("setup_key").toString(), membership, revision);
        });
    });
}

// Carry identity across every asynchronous step; a model row is only a view.
QVariantMap OmnuvSession::connectionTarget(int row) const
{
    if (!signedIn() || m_projectId.isEmpty() || m_machines->idAt(row).isEmpty()
        || m_machines->hostAt(row).isEmpty()) return {};
    return {{"id", m_machines->idAt(row)}, {"host", m_machines->hostAt(row)},
            {"project", m_projectId}, {"context", QString::number(m_context)}};
}

// Keyed by Core's machine id, not its name (3 October 2026): a machine made
// again under an old name inherited the deleted one's shape, and Play then
// resumed a desktop it should have restarted at the new resolution.
QString OmnuvSession::launchedShape(const QString& machineId) const
{
    return QSettings().value(QStringLiteral("omnuv/launchedFor/") + machineId).toString();
}

void OmnuvSession::setLaunchedShape(const QString& machineId, const QString& shape)
{
    QSettings().setValue(QStringLiteral("omnuv/launchedFor/") + machineId, shape);
}

int OmnuvSession::targetRow(const QVariantMap& target) const
{
    if (!signedIn() || target.value("project").toString() != m_projectId
        || target.value("context").toString() != QString::number(m_context)
        || target.value("id").toString().isEmpty()) return -1;
    for (int row = 0; row < m_machines->rowCount(); ++row) {
        if (m_machines->idAt(row) == target.value("id").toString()
            && m_machines->hostAt(row) == target.value("host").toString()) return row;
    }
    return -1;
}

void OmnuvSession::finishPairing(bool delivered)
{
    delete m_adoptScope;
    m_pairing->cancel();
    auto scope = m_pairScope;
    m_pairScope = nullptr;
    delete scope;
    if (!m_claimDeployment.isEmpty() && signedIn()) {
        auto reply = m_net.post(request(QStringLiteral("/v1/deployments/%1/stream-credentials/complete")
            .arg(m_claimDeployment), true),
            QJsonDocument(QJsonObject{{"attempt_id", m_claimAttempt}, {"delivered", delivered}}).toJson());
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
        // A lost acknowledgement is bounded by Core's non-renewable expiry.
    }
    m_claimDeployment.clear();
    m_claimAttempt.clear();
}

void OmnuvSession::deliverPin(const QVariantMap& target, const QString& pin)
{
    finishPairing();
    if (targetRow(target) < 0) return;
    m_pairScope = new QObject(this);
    m_claimAttempt = QUuid::createUuid().toString(QUuid::WithoutBraces);
    // End locally before the server's five-minute claim expires.
    QTimer::singleShot(240000, m_pairScope, [this]() {
        finishPairing();
        emit pairingFailed(tr("Automatic pairing timed out. Pair by hand or try again."), QString());
    });
    // A refresh can remove the instance or change its address without changing project.
    connect(m_machines, &MachineModel::countChanged, m_pairScope, [this, target]() {
        if (targetRow(target) < 0) { finishPairing(); emit connectionContextChanged(); }
    });
    // **The deployment by the row's own `app.deployment_id`** (the Instances
    // redesign, section 7): the list is not read again to find it. Only an
    // older Core, whose instances carry no `app`, is asked for its deployments.
    const auto known = m_machines->deploymentIdAt(targetRow(target));
    if (!known.isEmpty()) {
        m_claimDeployment = known;
        collectStreamLogin(target, pin, kLoginTries);
        return;
    }
    auto reply = m_net.get(request(QStringLiteral("/v1/deployments") + projectQuery(), true));
    connect(m_pairScope, &QObject::destroyed, reply, [reply]() { reply->disconnect(); reply->abort(); reply->deleteLater(); });
    connect(reply, &QNetworkReply::finished, m_pairScope, [this, reply, target, pin]() {
        reply->deleteLater();
        if (targetRow(target) < 0) { finishPairing(); return; }
        if (reply->error() != QNetworkReply::NoError) {
            m_pairing->giveUp(tr("Omnuv could not be reached to collect this machine's login.")); return;
        }
        for (const auto& value : QJsonDocument::fromJson(reply->readAll()).array()) {
            const auto d = value.toObject();
            if (d["instance_id"].toString() == target.value("id").toString()) {
                m_claimDeployment = d["id"].toString(); break;
            }
        }
        if (m_claimDeployment.isEmpty()) {
            qInfo() << "omnuv: pairing: no deployment carries this machine; pairing by hand";
            m_pairing->giveUp(tr("This machine has no automatic pairing login. Pair it by hand.")); return;
        }
        collectStreamLogin(target, pin, kLoginTries);
    });
}

void OmnuvSession::collectStreamLogin(const QVariantMap& target, const QString& pin, int triesLeft)
{
    if (!m_pairScope || targetRow(target) < 0) { finishPairing(); return; }
    auto reply = m_net.post(request(QStringLiteral("/v1/deployments/%1/stream-credentials/claim")
        .arg(m_claimDeployment), true), QJsonDocument(QJsonObject{{"attempt_id",m_claimAttempt}}).toJson());
    connect(m_pairScope, &QObject::destroyed, reply, [reply]() { reply->disconnect(); reply->abort(); reply->deleteLater(); });
    connect(reply, &QNetworkReply::finished, m_pairScope, [this, reply, target, pin, triesLeft]() {
        reply->deleteLater();
        if (targetRow(target) < 0) { finishPairing(); return; }
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto o = QJsonDocument::fromJson(reply->readAll()).object();
        const auto status = o["status"].toString();
        // **Every answer in the log** (30 September 2026: a pairing fell back
        // to "by hand" and nothing recorded why). The code and Core's status
        // word only; the password is never written.
        qInfo().noquote() << "omnuv: pairing: credential claim for deployment" << m_claimDeployment
                          << "returned" << code << (status.isEmpty() ? QStringLiteral("(no status)") : status)
                          << "attempt" << m_claimAttempt.left(8) << "tries left" << (triesLeft - 1);
        // A timeout may follow a committed claim. Retry its SAME attempt id.
        if ((code == 0 || code >= 500 || (code == 200 && status == "waiting")) && triesLeft > 1) {
            QTimer::singleShot(kLoginIntervalMs, m_pairScope, [this, target, pin, triesLeft]() {
                collectStreamLogin(target, pin, triesLeft - 1);
            });
            return;
        }
        if (code != 200 || status != "ready" || o["user"].toString().isEmpty() || o["password"].toString().isEmpty()) {
            m_pairing->giveUp(tr("Automatic pairing is unavailable. You can pair this machine by hand."),
                             tr("Credential claim returned %1 (%2).").arg(code).arg(status));
            return;
        }
        m_pairing->deliver(target.value("host").toString(), pin, QSysInfo::machineHostName(),
                          m_tunnel->address(), o["user"].toString(), o["password"].toString(),
                          m_machines->privateIpAt(targetRow(target)));
    });
}

QString OmnuvSession::configuredCoreUrl()
{
    if (!coreUrlOverride().isEmpty()) return coreUrlOverride();
    QString url = QSettings().value(QStringLiteral("omnuv/coreUrl")).toString();
    if (url.isEmpty()) url = QString::fromLocal8Bit(qgetenv("OMNUV_CORE_URL"));
    if (url.isEmpty()) url = productionCoreUrl();
    while (url.endsWith(QLatin1Char('/'))) url.chop(1);
    return url;
}

QString OmnuvSession::keyDeviceSetting(const QString& coreUrl)
{
    return QStringLiteral("omnuv/keyDevice/") + OmnuvCredentials::origin(coreUrl);
}

QString OmnuvSession::thisDeviceId() const
{
    const auto member = m_tunnel->membership().value("device_id").toString();
    if (!member.isEmpty()) return member;
    return m_fixture ? QString() : QSettings().value(keyDeviceSetting(m_coreUrl)).toString();
}

void OmnuvSession::registerStreamCertificate(bool force)
{
    const auto device = thisDeviceId();
    if (!signedIn() || device.isEmpty() || (!m_fixture && !OmnuvCredentials::secureCore(m_coreUrl))) return;
    const auto key = m_coreUrl + QLatin1Char(' ') + device;
    if (!force && m_streamCertificateFor == key) return;
    m_streamCertificateFor = key;
    const auto certificate = QString::fromLatin1(IdentityManager::get()->getCertificate());
    auto reply = m_net.put(request(QStringLiteral("/v1/devices/%1/stream-certificate").arg(device), true),
        QJsonDocument(QJsonObject{{"certificate", certificate}}).toJson());
    connect(reply, &QNetworkReply::finished, this, [this, reply, key]() {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (code == 200) {
            qInfo().noquote() << "omnuv: this device's streaming certificate is registered:"
                              << QJsonDocument::fromJson(reply->readAll()).object().value("fingerprint").toString().left(16);
            return;
        }
        // 404 is an older Core, or one with the switch off: pairing by PIN
        // goes on as before. Anything else is asked again on a later tick.
        qInfo().noquote() << "omnuv: the streaming certificate was not registered:" << code << reply->errorString();
        if (code != 404 && m_streamCertificateFor == key) m_streamCertificateFor.clear();
    });
}

OmnuvSession::Adoption OmnuvSession::adoptIdentity(NvComputer* computer, int status, const QJsonObject& answer)
{
    if (computer == nullptr || status != 200) return Adoption::No;
    const auto unique = answer.value("unique_id").toString();
    const QSslCertificate certificate(answer.value("certificate").toString().toLatin1(), QSsl::Pem);
    {
        QReadLocker lock(&computer->lock);
        // The host that answered at this address must be the Sunshine Core
        // describes: a certificate is never pinned on another machine's entry.
        if (unique.isEmpty() || computer->uuid.compare(unique, Qt::CaseInsensitive) != 0) return Adoption::No;
    }
    if (certificate.isNull()) return Adoption::No;
    if (!answer.value("admitted").toBool()) {
        return answer.value("allowed").toBool() ? Adoption::Wait : Adoption::No;
    }
    QWriteLocker lock(&computer->lock);
    computer->serverCert = certificate;
    return Adoption::Adopted;
}

void OmnuvSession::adoptStreamIdentity(QObject* computerManager, const QVariantMap& target)
{
    delete m_adoptScope;
    const auto host = target.value("host").toString();
    auto manager = qobject_cast<ComputerManager*>(computerManager);
    const int row = hostRowFor(computerManager, host);
    if (manager == nullptr || row < 0 || targetRow(target) < 0) {
        emit streamIdentityAnswered(host, false);
        return;
    }
    m_adoptScope = new QObject(this);
    QPointer<QObject> computers(computerManager);
    auto begin = [this, computers, target, host]() {
        const int now = computers ? hostRowFor(computers, host) : -1;
        if (now < 0) { delete m_adoptScope; emit streamIdentityAnswered(host, false); return; }
        registerStreamCertificate(true);
        askStreamIdentity(qobject_cast<ComputerManager*>(computers)->getComputers().at(now), computers, target, kAdmitTries);
    };
    if (!thisDeviceId().isEmpty()) { begin(); return; }
    // **The device id is the tunnel service's, read when it answers** (run
    // 121f28f1, 6 October 2026: `pair-machine` asked before its first reading
    // and paired by PIN without asking Core anything). Waited for, bounded;
    // the wait has a scope of its own, so it ends when the question starts.
    auto* waiting = new QObject(m_adoptScope);
    auto started = std::make_shared<bool>(false);
    connect(m_tunnel, &OmnuvTunnel::changed, waiting, [this, waiting, begin, started]() {
        if (*started || thisDeviceId().isEmpty()) return;
        *started = true;
        waiting->deleteLater();
        begin();
    });
    QTimer::singleShot(kMembershipWaitMs, waiting, [this, host, started]() {
        if (*started) return;
        qInfo().noquote() << "omnuv: pairing by certificate: this device has no network membership; pairing by PIN";
        delete m_adoptScope;
        emit streamIdentityAnswered(host, false);
    });
    m_tunnel->check();
}

void OmnuvSession::askStreamIdentity(NvComputer* computer, QObject* computerManager, const QVariantMap& target, int triesLeft)
{
    const auto host = target.value("host").toString();
    if (!m_adoptScope || targetRow(target) < 0) { delete m_adoptScope; emit streamIdentityAnswered(host, false); return; }
    const auto device = thisDeviceId();
    auto reply = m_net.get(request(QStringLiteral("/v1/instances/%1/stream-identity?device=%2")
        .arg(target.value("id").toString(), device), true));
    connect(m_adoptScope, &QObject::destroyed, reply, [reply]() { reply->disconnect(); reply->abort(); reply->deleteLater(); });
    QPointer<QObject> manager(computerManager);
    connect(reply, &QNetworkReply::finished, m_adoptScope, [this, reply, computer, manager, target, host, triesLeft]() {
        reply->deleteLater();
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // The computer is the manager's; it is asked for again by address so
        // an entry deleted meanwhile is never touched.
        const int row = manager ? hostRowFor(manager, host) : -1;
        auto computers = manager ? qobject_cast<ComputerManager*>(manager)->getComputers() : QVector<NvComputer*>();
        NvComputer* current = row >= 0 && computers.at(row) == computer ? computer : nullptr;
        const auto verdict = adoptIdentity(current, code, QJsonDocument::fromJson(reply->readAll()).object());
        qInfo().noquote() << "omnuv: pairing by certificate:" << host << "answered" << code
                          << (verdict == Adoption::Adopted ? "adopted" : verdict == Adoption::Wait ? "waiting" : "not here")
                          << "tries left" << (triesLeft - 1);
        if (verdict == Adoption::Wait && triesLeft > 1) {
            QTimer::singleShot(kAdmitIntervalMs, m_adoptScope, [this, computer, manager, target, triesLeft]() {
                askStreamIdentity(computer, manager, target, triesLeft - 1);
            });
            return;
        }
        delete m_adoptScope;
        if (verdict == Adoption::Adopted) {
            qobject_cast<ComputerManager*>(manager)->clientSideAttributeUpdated(current);
        }
        emit streamIdentityAnswered(host, verdict == Adoption::Adopted);
    });
}

void OmnuvSession::watchPairing(QObject* object)
{
    auto manager = qobject_cast<ComputerManager*>(object);
    if (!manager || m_pairManager == manager) return;
    if (m_pairManager) disconnect(m_pairManager, nullptr, this, nullptr);
    m_pairManager = manager;
    connect(manager, &ComputerManager::pairingCompleted, this,
        [this](NvComputer* computer, const QString& error) {
            emit hostPairingFinished(computer->manualAddress.address(), error.isEmpty() ? QVariant() : QVariant(error));
        });
}

int OmnuvSession::hostRowFor(QObject* computerManager, const QString& address) const
{
    auto manager = qobject_cast<ComputerManager*>(computerManager);
    if (manager == nullptr || address.isEmpty()) {
        return -1;
    }

    // `addNewHostManually` puts the address through
    // QUrl::fromUserInput("moonlight://" + address) and keeps url.host(), and
    // QUrl lowercases hosts. So compare the way it stored it, not the way we
    // typed it, or a machine named GPU-1.internal is never found again.
    const QString wanted = address.toLower();

    const QVector<NvComputer*> computers = manager->getComputers();
    for (int row = 0; row < computers.count(); row++) {
        NvComputer* computer = computers.at(row);
        if (computer != nullptr && computer->manualAddress.address().toLower() == wanted
            && !m_staleHosts.contains(computer->uuid)) {
            return row;
        }
    }
    return -1;
}

static QString streamHostKey(const QString& uuid)
{
    return QStringLiteral("omnuv/streamHostMachine/") + uuid;
}

bool OmnuvSession::keepStreamHost(const QString& madeFor, const QString& machine, bool online)
{
    return !machine.isEmpty() && (madeFor == machine || (madeFor.isEmpty() && online));
}

int OmnuvSession::streamHostFor(QObject* computerManager, const QVariantMap& target)
{
    auto manager = qobject_cast<ComputerManager*>(computerManager);
    const QString host = target.value(QStringLiteral("host")).toString();
    if (manager == nullptr || host.isEmpty()) {
        return -1;
    }
    // **Every entry at this address, not the first** (the client audit of 3
    // October 2026): two generations of a machine can each have left one, and
    // keeping the first that passed would let the next lookup by address find
    // the other. Each is kept only for this machine; the rest are taken away.
    const QString wanted = host.toLower();
    const QString id = target.value(QStringLiteral("id")).toString();
    QSettings settings;
    int kept = -1;
    const QVector<NvComputer*> computers = manager->getComputers();
    for (int row = 0; row < computers.count(); row++) {
        NvComputer* computer = computers.at(row);
        if (computer == nullptr) continue;
        QString uuid;
        QString address;
        bool online = false;
        {
            QReadLocker lock(&computer->lock);
            uuid = computer->uuid;
            address = computer->manualAddress.address().toLower();
            online = computer->state == NvComputer::CS_ONLINE;
        }
        if (address != wanted || m_staleHosts.contains(uuid)) continue;
        const QString madeFor = settings.value(streamHostKey(uuid)).toString();
        if (kept < 0 && keepStreamHost(madeFor, id, online)) {
            settings.setValue(streamHostKey(uuid), id);
            kept = row;
            continue;
        }
        qInfo().noquote() << "omnuv: play: the saved streaming host at" << host << "was made for"
                          << (madeFor.isEmpty() ? QStringLiteral("an earlier machine") : madeFor)
                          << "and is not this one's; taking it away";
        m_staleHosts.insert(uuid);
        settings.remove(streamHostKey(uuid));
        manager->deleteHost(computer);
    }
    return kept;
}

void OmnuvSession::rememberStreamHost(QObject* computerManager, const QVariantMap& target)
{
    auto manager = qobject_cast<ComputerManager*>(computerManager);
    const int row = hostRowFor(computerManager, target.value(QStringLiteral("host")).toString());
    if (manager == nullptr || row < 0) {
        return;
    }
    NvComputer* computer = manager->getComputers().at(row);
    QString uuid;
    {
        QReadLocker lock(&computer->lock);
        uuid = computer->uuid;
    }
    if (!uuid.isEmpty()) {
        QSettings().setValue(streamHostKey(uuid), target.value(QStringLiteral("id")).toString());
    }
}

bool OmnuvSession::shouldStartHidden()
{
    // Fixture launches always show their window and never consume first run.
    if (m_fixture) return false;
    QSettings settings;
    const bool ranBefore = settings.value(QStringLiteral("omnuv/hasRunBefore"), false).toBool();
    settings.setValue(QStringLiteral("omnuv/hasRunBefore"), true);
    settings.sync();

    return ranBefore && m_autostart != nullptr && m_autostart->enabled();
}

void OmnuvSession::setWindowVisible(bool visible)
{
    m_windowVisible = visible;
    if (visible) {
        // Mica behind the window, asked for from here because this is the first
        // moment there is a window to ask about: applying it once after
        // `engine.load()` would also work until the first time Qt destroyed and
        // recreated the native window, and then stop, silently. Idempotent per
        // handle, so the repetition costs a comparison — see
        // `OmnuvAppearance::applyBackdrop`.
        //
        // Above the early return below rather than after it, because that
        // return fires on the very first call: the refresh timer already starts
        // at the visible interval.
        m_appearance->applyBackdrop();
    }

    const int want = visible ? kRefreshVisibleMs : kRefreshHiddenMs;
    if (m_refreshTimer.interval() == want) {
        return;
    }
    m_refreshTimer.setInterval(want);
    // Logged because it is otherwise invisible: the rate only shows up as the
    // gap between two requests, and on a client that is not signed in there
    // are no requests to measure.
    qInfo("Omnuv: window %s, polling every %d s",
          visible ? "shown" : "hidden", want / 1000);

    // Refresh straight away when the window opens rather than making the
    // person wait out the remainder of a 60-second tick to see current state.
    // The opposite direction needs nothing: going quiet can wait.
    if (visible && m_refreshTimer.isActive()) {
        refresh(true);
    }
}

// Registered here rather than in main.cpp, which belongs to upstream. This
// runs before the QML engine is built, which is all registration needs.
static void registerOmnuvTypes()
{
    qmlRegisterSingletonType<OmnuvSession>("Omnuv", 1, 0, "Omnuv",
                                           [](QQmlEngine*, QJSEngine*) -> QObject* {
                                               auto* session = new OmnuvSession();
                                               // The title bar says the product's name. The
                                               // *application* name stays `OmnuvClient` —
                                               // settings, the credential target and the log
                                               // directory are keyed on it — and with no display
                                               // name set Qt titled the window with that.
                                               QGuiApplication::setApplicationDisplayName(QStringLiteral("Omnuv"));
                                               // The tray is created here rather than in main.cpp
                                               // because this is our file and that one is
                                               // upstream's. By the time the QML engine resolves
                                               // this singleton the QApplication exists, which is
                                               // what a QSystemTrayIcon needs; at registration
                                               // time it does not.
                                               OmnuvTray::create(session, session);
                                               return session;
                                           });
    qmlRegisterUncreatableType<MachineModel>("Omnuv", 1, 0, "MachineModel",
                                             QStringLiteral("Machines come from Omnuv.machines"));
    qmlRegisterUncreatableType<OmnuvEstate>("Omnuv", 1, 0, "OmnuvEstate",
                                            QStringLiteral("The estate comes from Omnuv.estate"));
    qmlRegisterUncreatableType<OmnuvRead>("Omnuv", 1, 0, "OmnuvRead",
                                          QStringLiteral("Reads come from Omnuv.estate"));

    // Two QML files of ours, registered as types in the same module so that the
    // `import Omnuv 1.0` most files already carry brings them along.
    //
    // This is how a QML file becomes a type in a **qmake** project. There is no
    // `qmldir` anywhere in this tree and no QML module: `qt_add_qml_module` is
    // a CMake command, and the alternative — a directory import — would need an
    // extra import line in every consumer including upstream's `main.qml`. A
    // URL registration needs none, because the module is already imported.
    qmlRegisterSingletonType(QUrl(QStringLiteral("qrc:/omnuv/Theme.qml")),
                             "Omnuv", 1, 0, "Theme");

    // And the view itself, so `main.qml` can ask whether what the StackView is
    // showing is ours — `stackView.currentItem instanceof OmnuvView` — and keep
    // upstream's toolbar off our screens without hard-coding a URL or a name in
    // a string comparison.
    //
    // The view is *pushed* by URL (`main.qml`, `push("qrc:/omnuv/OmnuvView.qml")`)
    // rather than by this type, and that is fine: a composite type is identified
    // by its URL, so the instance the push creates is an instance of this type.
    // Upstream relies on exactly that today — `PcView` is pushed as the string
    // `qrc:/gui/PcView.qml` and matched with `instanceof PcView` — the only
    // difference being that upstream's name comes from QML's implicit
    // same-directory resolution, which does not reach us in `qrc:/omnuv/`.
    qmlRegisterType(QUrl(QStringLiteral("qrc:/omnuv/OmnuvView.qml")),
                    "Omnuv", 1, 0, "OmnuvView");

    // Nothing else of ours is registered, and nothing needs to be. A `.qml`
    // in `qrc:/omnuv/` is a type to every other file in that directory through
    // QML's implicit directory import, exactly as upstream's `PcView` finds
    // `NavigableDialog` in `qrc:/gui/`. Two registrations were added here on
    // 15 September on the belief that implicit resolution did not reach a
    // `qrc:` directory; the window stayed blank, and the cause was a property
    // that does not exist (`font.families`, see `Theme.qml`). They were
    // withdrawn with the belief.
}
Q_COREAPP_STARTUP_FUNCTION(registerOmnuvTypes)

// ------------------------------------------------------------ deploy, delete

void OmnuvSession::setOrdering(bool ordering)
{
    if (m_ordering == ordering) return;
    m_ordering = ordering;
    emit orderingChanged();
}

namespace {
// Core's sentence when it gave one, else the status, so a refusal is never
// shown as nothing.
QString refusalOf(QNetworkReply* reply, const QByteArray& body)
{
    const auto said = QJsonDocument::fromJson(body).object().value("error").toString().trimmed();
    if (!said.isEmpty()) return said;
    return QObject::tr("Omnuv answered %1.")
        .arg(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
}
}

void OmnuvSession::loadOffers()
{
    if (!signedIn()) return;
    const auto context = m_context;
    // Two reads, joined here: the recipes, and what is on sale to run them.
    auto recipes = m_net.get(request(QStringLiteral("/v1/recipes"), true));
    auto capacity = m_net.get(request(QStringLiteral("/v1/capacity"), true));
    auto left = std::make_shared<int>(2);
    auto recipeList = std::make_shared<QJsonArray>();
    auto gpus = std::make_shared<QVariantList>();
    auto joined = [this, context, left, recipeList, gpus]() {
        if (--*left > 0 || context != m_context) return;
        QVariantList offers;
        for (const auto& value : *recipeList) {
            const auto r = value.toObject();
            // Private only: see `offers` in the header for why.
            if (!r.value("private_only").toBool()) continue;
            const auto gpu = r.value("gpu").toString();
            offers.append(QVariantMap{
                {"id", r.value("id").toString()},
                {"name", r.value("display_name").toString()},
                {"description", r.value("description").toString()},
                {"gpu", gpu},
                {"machine", tr("%1 vCPU · %2 GiB · %3 GiB disk")
                     .arg(r.value("vcpus").toInt()).arg(r.value("memory_gb").toInt()).arg(r.value("disk_gb").toInt())},
                {"gpus", gpu == QLatin1String("none") ? QVariantList() : *gpus},
            });
        }
        m_offers = offers;
        emit offersChanged();
    };
    connect(recipes, &QNetworkReply::finished, this, [recipes, recipeList, joined]() {
        recipes->deleteLater();
        if (recipes->error() == QNetworkReply::NoError)
            *recipeList = QJsonDocument::fromJson(recipes->readAll()).array();
        joined();
    });
    connect(capacity, &QNetworkReply::finished, this, [capacity, gpus, joined]() {
        capacity->deleteLater();
        if (capacity->error() == QNetworkReply::NoError) {
            // The console sells from eu-west; the first region with cards
            // stands in when a site has no region of that name.
            QJsonArray regions = QJsonDocument::fromJson(capacity->readAll()).array(), chosen;
            for (const auto& r : regions)
                if (r.toObject().value("region").toString() == QLatin1String("eu-west")) chosen = r.toObject().value("gpus").toArray();
            for (int i = 0; chosen.isEmpty() && i < regions.size(); ++i) chosen = regions[i].toObject().value("gpus").toArray();
            for (const auto& g : chosen) {
                const auto o = g.toObject();
                const int available = o.value("available").toInt();
                gpus->append(QVariantMap{
                    {"model", o.value("model").toString()},
                    {"available", available},
                    // A price is an estimate while nothing charges.
                    {"label", available > 0
                         ? tr("%1 · about €%2/h").arg(o.value("model").toString(), o.value("price_per_hour").toString())
                         : tr("%1 · none free").arg(o.value("model").toString())},
                });
            }
        }
        joined();
    });
}

void OmnuvSession::deploy(const QString& recipe, const QString& name, const QString& gpuModel, int count)
{
    if (!signedIn() || m_ordering) return;
    const auto trimmed = name.trimmed();
    if (recipe.isEmpty() || trimmed.isEmpty()) {
        emit deployFinished(false, tr("Give the machine a name."));
        return;
    }
    if (count < 1) {
        emit deployFinished(false, tr("Ask for at least one machine."));
        return;
    }
    QJsonObject body{{"name", trimmed}};
    if (!gpuModel.isEmpty()) body.insert("gpu", QJsonObject{{"model", gpuModel}, {"count", 1}});
    // One machine is a recipe deployed alone. More are a group, held whole and
    // started together (Core's machine groups): all of them or none, so a
    // refusal leaves nothing behind to clean up.
    const bool group = count > 1;
    QString path = QStringLiteral("/v1/recipes/%1/deploy").arg(recipe);
    if (group) {
        body.insert("count", count);
        body.insert("recipe", recipe);
        path = QStringLiteral("/v1/instance-groups");
    }
    setOrdering(true);
    const auto context = m_context;
    auto reply = m_net.post(request(path + projectQuery(), true), QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, trimmed, count, group, context]() {
        reply->deleteLater();
        setOrdering(false);
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        if (code == 200 || code == 201) {
            emit deployFinished(true, group
                ? tr("%1 machines, %2-1 to %2-%1, are held together and start at the same time. They appear here once their provider has them running.").arg(count).arg(trimmed)
                : tr("Starting %1. It appears here once its provider has it running.").arg(trimmed));
        } else if (code == 0) {
            emit deployFinished(false, group
                ? tr("Omnuv did not answer, so the %1 machines named %2 may or may not exist. Wait for the list to refresh before deploying again.").arg(count).arg(trimmed)
                : tr("Omnuv did not answer, so %1 may or may not exist. Wait for the list to refresh before deploying again.").arg(trimmed));
        } else {
            emit deployFinished(false, refusalOf(reply, bytes));
        }
        refresh(true);
    });
}

QString OmnuvSession::nameProblem(const QString& name, int count)
{
    // Core's rule and Core's sentences (`instances::valid_machine_name`), so
    // the form says while it is typed what Core would say after.
    const QString stem = name.trimmed();
    QStringList names;
    if (count <= 1) names << stem;
    else for (int i = 1; i <= count; ++i) names << QStringLiteral("%1-%2").arg(stem).arg(i);
    static const QRegularExpression allowed(QStringLiteral("^[A-Za-z0-9-]+$"));
    for (const auto& n : names) {
        QString why;
        if (n.isEmpty() || n.size() > 48) why = QStringLiteral("name must be 1-48 characters");
        else if (!allowed.match(n).hasMatch())
            why = QStringLiteral("name may use letters, digits and hyphens only — it becomes a DNS name");
        else if (n.startsWith('-') || n.endsWith('-')) why = QStringLiteral("name cannot start or end with a hyphen");
        if (!why.isEmpty()) return count > 1 ? QStringLiteral("%1: %2").arg(n, why) : why;
    }
    return QString();
}

QString OmnuvSession::newIdempotencyKey()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

void OmnuvSession::loadDeployables()
{
    if (!signedIn()) return;
    const auto context = m_context;
    m_deployablesProblem.clear();
    auto catalogue = m_net.get(request(QStringLiteral("/v1/catalog/deployables"), true));
    auto capacity = m_net.get(request(QStringLiteral("/v1/capacity"), true));
    auto left = std::make_shared<int>(2);
    auto items = std::make_shared<QVariantList>();
    auto gpus = std::make_shared<QVariantList>();
    auto olderCore = std::make_shared<bool>(false);
    auto problem = std::make_shared<QString>();
    auto joined = [this, context, left, items, gpus, olderCore, problem]() {
        if (--*left > 0 || context != m_context) return;
        if (*olderCore) {
            // A Core with no catalogue: its recipes stand in, as the dialog
            // read them before (`loadOffers`), as apps with their one size.
            connect(this, &OmnuvSession::offersChanged, this, [this, gpus]() {
                QVariantList fallback;
                for (const auto& v : m_offers) {
                    const auto o = v.toMap();
                    fallback.append(QVariantMap{
                        {"kind", "recipe"}, {"group", "apps"}, {"id", o.value("id")}, {"name", o.value("name")},
                        {"mark", "linux"}, {"summary", o.value("description")}, {"gpu", o.value("gpu")},
                        {"sizes", QVariantList{QVariantMap{{"id", "recipe"}, {"name", tr("Its size")}, {"label", o.value("machine")}}}},
                        {"available", true}, {"olderCore", true}});
                }
                m_deployables = fallback;
                m_saleGpus = *gpus;
                emit deployablesChanged();
            }, Qt::SingleShotConnection);
            loadOffers();
            return;
        }
        m_deployables = *items;
        m_saleGpus = *gpus;
        m_deployablesProblem = *problem;
        emit deployablesChanged();
    };
    connect(catalogue, &QNetworkReply::finished, this, [catalogue, items, olderCore, problem, joined]() {
        catalogue->deleteLater();
        const int code = catalogue->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = catalogue->readAll();
        if (code == 404) *olderCore = true;
        else if (catalogue->error() != QNetworkReply::NoError)
            *problem = code == 0 ? tr("Could not reach Omnuv to read what can be deployed.") : refusalOf(catalogue, bytes);
        else {
            for (const auto& v : QJsonDocument::fromJson(bytes).array()) {
                auto o = v.toObject().toVariantMap();
                // A size reads "4 vCPU · 8 GiB · 60 GiB disk" wherever it is shown.
                QVariantList sizes;
                for (const auto& sv : o.value("sizes").toList()) {
                    auto m = sv.toMap();
                    m["label"] = tr("%1 vCPU · %2 GiB · %3 GiB disk").arg(m.value("vcpus").toInt())
                        .arg(m.value("memory_gib").toInt()).arg(m.value("disk_gib").toInt());
                    sizes.append(m);
                }
                o["sizes"] = sizes;
                // The tile's mark, by the card's own rule: a Windows image's says so.
                o["mark"] = MachineModel::markFor(o.value("mark").toString(), o.value("os_family").toString());
                items->append(o);
            }
            // Apps first, then plain instances; Core's order inside each.
            std::stable_sort(items->begin(), items->end(), [](const QVariant& a, const QVariant& b) {
                return a.toMap().value("group").toString() == QLatin1String("apps")
                    && b.toMap().value("group").toString() != QLatin1String("apps");
            });
        }
        joined();
    });
    connect(capacity, &QNetworkReply::finished, this, [capacity, gpus, joined]() {
        capacity->deleteLater();
        if (capacity->error() == QNetworkReply::NoError) {
            // Free counts summed over regions, one row per model, cheapest first.
            QMap<QString, QVariantMap> by;
            for (const auto& r : QJsonDocument::fromJson(capacity->readAll()).array()) {
                for (const auto& g : r.toObject().value("gpus").toArray()) {
                    const auto o = g.toObject();
                    auto& row = by[o.value("model").toString()];
                    row["model"] = o.value("model").toString();
                    row["free"] = row.value("free").toInt() + o.value("available").toInt();
                    if (!row.contains("price")) row["price"] = o.value("price_per_hour").toString();
                }
            }
            for (auto row : by) gpus->append(row);
            std::stable_sort(gpus->begin(), gpus->end(), [](const QVariant& a, const QVariant& b) {
                return a.toMap().value("price").toString().toDouble() < b.toMap().value("price").toString().toDouble();
            });
        }
        joined();
    });
}

namespace {
// The web's llm.ts, word for word: what a form says of a layout.
QString gibOf(double mib) { return QString::number(mib / 1024.0, 'f', 1); }

QString contextWords(qint64 tokens)
{
    if (tokens <= 0) return QString();
    const qint64 step = tokens >= 10000 ? 1000 : 100;
    const QLocale british(QLocale::English, QLocale::UnitedKingdom);
    return QObject::tr("about %1 tokens of context").arg(british.toString((tokens / step) * step));
}

QString whyNotWords(const QJsonObject& w)
{
    const QLocale british(QLocale::English, QLocale::UnitedKingdom);
    const auto code = w.value("code").toString();
    if (code == QLatin1String("weights_too_large"))
        return QObject::tr("Does not fit: it needs %1 GiB on each card, and a card offers %2 GiB.")
            .arg(gibOf(w.value("needed_mib").toDouble()), gibOf(w.value("usable_mib").toDouble()));
    if (code == QLatin1String("context_too_short"))
        return QObject::tr("Loads, with room for only %1 tokens of context; %2 is the least offered.")
            .arg(british.toString(w.value("max_context").toInteger()), british.toString(w.value("min_context").toInteger()));
    if (code == QLatin1String("heads_not_divisible"))
        return QObject::tr("This model cannot be divided evenly over that many cards in one machine.");
    if (code == QLatin1String("uneven_machines")) return QObject::tr("Each machine must hold the same number of cards.");
    if (code == QLatin1String("link_gate"))
        return QObject::tr("Fits, and is not offered yet: these cards are on different providers, and a model is split across providers only where they reach each other directly.");
    if (code == QLatin1String("cross_provider_not_open"))
        return QObject::tr("Fits, and is not offered here yet: these cards are on different providers, and a model is not split across providers on this site yet.");
    if (code == QLatin1String("not_cached"))
        return QObject::tr("Fits, and is not offered here yet: no provider with these cards holds this model.");
    if (code == QLatin1String("no_free_card")) return QObject::tr("Fits, and these cards are in use now.");
    if (code == QLatin1String("no_cards")) return QObject::tr("No cards.");
    // A reason this client does not know is said as Core named it, never
    // dropped: the choice is greyed out and must say something.
    return QObject::tr("Not offered (%1).").arg(code);
}

QString layoutLabel(const QStringList& cards, int machines, int providers)
{
    QStringList seen;
    QMap<QString, int> counts;
    for (const auto& c : cards) {
        if (!counts.contains(c)) seen.append(c);
        counts[c] += 1;
    }
    QStringList parts;
    for (const auto& model : seen) {
        const int n = counts.value(model);
        parts.append(cards.size() == 1 || n > 1 ? QStringLiteral("%1 × %2").arg(n).arg(model) : model);
    }
    const auto joined = parts.join(QStringLiteral(" + "));
    if (providers > 1)
        return QObject::tr("%1 on %2 providers").arg(joined, providers == 2 ? QObject::tr("two") : QString::number(providers));
    if (machines > 1) return QObject::tr("%1 in %2 machines").arg(joined).arg(machines);
    return cards.size() > 1 ? QObject::tr("%1 in one machine").arg(joined) : joined;
}
}

QString OmnuvSession::crossProviderWords()
{
    return tr("This splits the model across two providers. Each provider holding a part of it can read what passes through that part, "
              "and the parts talk over the internet: a long prompt takes longer to start (about 7 s for 2,000 tokens, measured) "
              "and answers come at about 20 tokens a second.");
}

QVariantList OmnuvSession::shapeLlmOptions(const QByteArray& answer)
{
    QVariantList models;
    for (const auto& mv : QJsonDocument::fromJson(answer).object().value("models").toArray()) {
        const auto m = mv.toObject();
        QVariantList layouts;
        bool anyOffered = false;
        for (const auto& lv : m.value("layouts").toArray()) {
            const auto l = lv.toObject();
            QStringList cards;
            for (const auto& c : l.value("cards").toArray()) cards.append(c.toString());
            const int machines = l.value("machines").toInt(1);
            const int providers = l.value("providers").toInt(1);
            const bool offered = l.value("offered").toBool();
            const bool fits = l.value("fits").toBool();
            // asRequest: one machine of one kind of card is `gpu`, as every
            // other deploy says its cards; anything else is the layout itself.
            QVariantMap ask;
            if (!cards.isEmpty()) {
                const bool alike = std::all_of(cards.begin(), cards.end(), [&](const QString& c) { return c == cards.first(); });
                if (machines == 1 && providers == 1 && alike)
                    ask["gpu"] = QVariantMap{{"model", cards.first()}, {"count", int(cards.size())}};
                else {
                    ask["llm_layout"] = QVariantMap{{"cards", cards}, {"machines", machines}};
                    if (providers > 1) ask["spread"] = QStringLiteral("allow");
                }
            }
            const auto optInSaid = l.value("opt_in");
            const bool optIn = optInSaid.toString() == QLatin1String("cross_provider")
                || ((optInSaid.isNull() || optInSaid.isUndefined()) && providers > 1);
            QString words;
            if (!offered) words = whyNotWords(l.value("why_not").toObject());
            else {
                words = contextWords(l.value("max_context").toInteger());
                if (optIn) words = tr("%1 · split across providers, which you are asked to agree to").arg(words);
            }
            anyOffered = anyOffered || offered;
            layouts.append(QVariantMap{
                {"key", QStringLiteral("%1/%2/%3").arg(cards.join('+')).arg(machines).arg(providers)},
                {"label", layoutLabel(cards, machines, providers)},
                {"words", words},
                {"offered", offered},
                {"fits", fits},
                {"choosable", offered && !ask.isEmpty()},
                {"split", machines > 1},
                {"opt_in", optIn},
                {"machines", machines},
                {"cards", cards},
                {"request", ask},
            });
        }
        // ordered: offered, then fits, then the rest; fewer cards, then fewer providers.
        std::stable_sort(layouts.begin(), layouts.end(), [](const QVariant& a, const QVariant& b) {
            const auto x = a.toMap(), y = b.toMap();
            auto rank = [](const QVariantMap& l) { return l.value("offered").toBool() ? 0 : l.value("fits").toBool() ? 1 : 2; };
            if (rank(x) != rank(y)) return rank(x) < rank(y);
            const auto cx = x.value("cards").toStringList().size(), cy = y.value("cards").toStringList().size();
            if (cx != cy) return cx < cy;
            return x.value("key").toString().section('/', 2).toInt() < y.value("key").toString().section('/', 2).toInt();
        });
        models.append(QVariantMap{
            {"id", m.value("id").toString()},
            {"display_name", m.value("display_name").toString()},
            {"weights_gb", m.value("weights_gb").toDouble()},
            {"none_offered", !anyOffered},
            {"layouts", layouts},
        });
    }
    return models;
}

void OmnuvSession::loadLlmOptions()
{
    if (!signedIn()) return;
    const auto context = m_context;
    auto reply = m_net.get(request(QStringLiteral("/v1/llm/options"), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, context]() {
        reply->deleteLater();
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        if (reply->error() == QNetworkReply::NoError) {
            m_llmModels = shapeLlmOptions(bytes);
            m_llmProblem.clear();
            m_llmRead = true;
        } else {
            m_llmProblem = code == 0 ? tr("Could not reach Omnuv.") : refusalOf(reply, bytes);
        }
        emit llmOptionsChanged();
    });
}

void OmnuvSession::deployItem(const QVariantMap& body, const QString& key)
{
    if (!signedIn() || m_ordering) return;
    const auto item = body.value("item").toMap();
    const auto name = body.value("name").toString().trimmed();
    const int count = qMax(1, body.value("count").toInt());
    const auto why = nameProblem(name, count);
    if (!why.isEmpty()) { emit deployRefused(QStringLiteral("name"), QStringLiteral("name_invalid"), why); return; }
    if (key.isEmpty()) return;
    // A recipe from an older Core's list has no `/v1/deploy` to go to.
    if (body.value("olderCore").toBool()) {
        const auto gpu = body.value("gpu").toMap().value("model").toString();
        deploy(item.value("id").toString(), name, gpu, count);
        return;
    }
    QVariantMap sent = body;
    sent.remove("olderCore");
    sent["name"] = name;
    sent["count"] = count;
    auto req = request(QStringLiteral("/v1/deploy") + projectQuery(), true);
    req.setRawHeader("Idempotency-Key", key.toLatin1());
    setOrdering(true);
    const auto context = m_context;
    auto reply = m_net.post(req, QJsonDocument(QJsonObject::fromVariantMap(sent)).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, name, count, context]() {
        reply->deleteLater();
        setOrdering(false);
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        const auto o = QJsonDocument::fromJson(bytes).object();
        if (code == 200 || code == 201) {
            const auto made = o.value("instances").toArray().toVariantList();
            emit deployed(made);
            emit deployFinished(true, count > 1
                ? tr("Deploying %1-1 to %1-%2.").arg(name).arg(count)
                : tr("Deploying %1.").arg(name));
            refresh(true);
        } else if (code == 0) {
            // Unanswered: Deploy again sends the same key, so it cannot rent two.
            emit deployRefused(QString(), QString(), tr("Omnuv did not answer. Deploy again is safe: it cannot make a second %1.").arg(name));
        } else {
            emit deployRefused(o.value("field").toString(), o.value("code").toString(), refusalOf(reply, bytes));
        }
    });
}

void OmnuvSession::power(const QString& machineId, const QString& action)
{
    static const QStringList known{QStringLiteral("start"), QStringLiteral("stop"), QStringLiteral("reboot")};
    if (!signedIn() || machineId.isEmpty() || !known.contains(action)) return;
    QString name;
    for (int r = 0; r < m_machines->rowCount(); ++r)
        if (m_machines->idAt(r) == machineId) name = m_machines->nameAt(r);
    if (name.isEmpty()) return;
    const auto context = m_context;
    auto reply = m_net.post(request(QStringLiteral("/v1/instances/%1/%2").arg(machineId, action) + projectQuery(), true), QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply, name, action, context]() {
        reply->deleteLater();
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        if (code >= 200 && code < 300) {
            emit actionFinished(true, action == QLatin1String("start") ? tr("Starting %1.").arg(name)
                                    : action == QLatin1String("stop") ? tr("Stopping %1.").arg(name)
                                    : tr("Restarting %1.").arg(name));
        } else if (code == 0) {
            emit actionFinished(false, tr("Omnuv did not answer. Wait for the list to refresh to see what %1 is doing.").arg(name));
        } else {
            emit actionFinished(false, refusalOf(reply, bytes));
        }
        refresh(true);
    });
}

QVariantMap OmnuvSession::groupView(const QJsonObject& g)
{
    // **The buyer console's words for each phase** (console-shared's
    // `groups.ts`), so the two surfaces say one thing about one group.
    struct Words { const char* label; const char* says; };
    static const QHash<QString, Words> phases{
        { QStringLiteral("holding"), { QT_TR_NOOP("Held"), QT_TR_NOOP("Every machine is being built and held stopped. None starts until all of them are prepared.") } },
        { QStringLiteral("committed"), { QT_TR_NOOP("Starting"), QT_TR_NOOP("Every machine was prepared. They are being started together.") } },
        { QStringLiteral("running"), { QT_TR_NOOP("Running"), QT_TR_NOOP("Every machine has started. From here each one is an ordinary instance.") } },
        { QStringLiteral("degraded"), { QT_TR_NOOP("Needs attention"), QT_TR_NOOP("A machine did not start in time or was lost. Omnuv is building it again elsewhere while the others run.") } },
        { QStringLiteral("aborting"), { QT_TR_NOOP("Cancelling"), QT_TR_NOOP("The group will not be created. Its machines are being removed.") } },
        { QStringLiteral("aborted"), { QT_TR_NOOP("Not created"), QT_TR_NOOP("The group was not created and nothing of it was kept.") } },
        { QStringLiteral("disbanding"), { QT_TR_NOOP("Disbanding"), QT_TR_NOOP("The group is being taken apart. Its machines are being removed.") } },
        { QStringLiteral("disbanded"), { QT_TR_NOOP("Disbanded"), QT_TR_NOOP("The group was taken apart and its machines are gone.") } },
    };
    const QString phase = g.value(QStringLiteral("phase")).toString();
    QVariantMap out;
    out[QStringLiteral("id")] = g.value(QStringLiteral("id")).toString();
    out[QStringLiteral("name")] = g.value(QStringLiteral("name")).toString();
    out[QStringLiteral("phase")] = phase;
    // A phase this client does not know is shown as Core's own word.
    const auto words = phases.constFind(phase);
    out[QStringLiteral("label")] = words != phases.constEnd() ? tr(words->label) : phase;
    out[QStringLiteral("says")] = words != phases.constEnd() ? tr(words->says) : QString();
    // Only a held group is cancelled as a group; a committed one's machines
    // are deleted one by one (`groups.ts`, `cancellable`).
    out[QStringLiteral("cancellable")] = phase == QLatin1String("holding");
    out[QStringLiteral("prepared")] = tr("%1 of %2 prepared")
        .arg(g.value(QStringLiteral("prepared")).toInt()).arg(g.value(QStringLiteral("count")).toInt());
    out[QStringLiteral("policy")] = g.value(QStringLiteral("policy")).toString() == QLatin1String("gang")
        ? tr("All or nothing") : tr("Repairs a machine that fails to start");
    const QDateTime ends = QDateTime::fromString(g.value(QStringLiteral("hold_expires_at")).toString(), Qt::ISODateWithMs);
    out[QStringLiteral("holdEnds")] = phase == QLatin1String("holding") && ends.isValid()
        ? tr("A group not ready by %1 is not created.").arg(QLocale().toString(ends.toLocalTime(), QLocale::ShortFormat))
        : QString();
    out[QStringLiteral("because")] = g.value(QStringLiteral("decided_because")).toString();
    QVariantList members;
    for (const auto& v : g.value(QStringLiteral("members")).toArray()) {
        const QJsonObject m = v.toObject();
        members.append(QVariantMap{
            { QStringLiteral("name"), m.value(QStringLiteral("name")).toString() },
            { QStringLiteral("status"), m.value(QStringLiteral("status")).toString() },
        });
    }
    out[QStringLiteral("members")] = members;
    return out;
}

void OmnuvSession::loadGroup(const QString& groupId)
{
    // The id goes into a path, so it is held to the shape Core gives one.
    if (!signedIn() || QUuid::fromString(groupId).isNull()) return;
    const auto context = m_context;
    auto reply = m_net.get(request(QStringLiteral("/v1/instance-groups/%1").arg(groupId) + projectQuery(), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, groupId, context]() {
        reply->deleteLater();
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        if (code == 401) {
            accessTakenBack();
            return;
        }
        const auto doc = QJsonDocument::fromJson(bytes);
        if (code == 200 && doc.isObject()) {
            emit groupLoaded(groupId, groupView(doc.object()));
        } else if (code == 404) {
            emit groupFailed(groupId, tr("This project has no such group. It may have been taken apart."));
        } else if (code == 0) {
            emit groupFailed(groupId, tr("Omnuv did not answer, so the group could not be read. Its machines are not affected."));
        } else {
            emit groupFailed(groupId, refusalOf(reply, bytes));
        }
    });
}

void OmnuvSession::cancelGroup(const QString& groupId, const QString& name)
{
    if (!signedIn() || QUuid::fromString(groupId).isNull()) return;
    const auto context = m_context;
    auto reply = m_net.deleteResource(request(QStringLiteral("/v1/instance-groups/%1").arg(groupId) + projectQuery(), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, groupId, name, context]() {
        reply->deleteLater();
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        if (code >= 200 && code < 300) {
            emit actionFinished(true, tr("Cancelling the hold on %1: its machines are removed and nothing is started.").arg(name));
        } else if (code == 0) {
            emit actionFinished(false, tr("Omnuv did not answer. The group is read again to show whether the hold was cancelled."));
        } else {
            emit actionFinished(false, refusalOf(reply, bytes));
        }
        loadGroup(groupId);
        refresh(true);
    });
}

QString OmnuvSession::consoleLinkFor(const QString& machineId) const
{
    if (consoleUrl().isEmpty() || machineId.isEmpty()) return QString();
    QUrl page(consoleUrl() + QStringLiteral("/compute/instances"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("focus"), machineId);
    query.addQueryItem(QStringLiteral("panel"), QStringLiteral("console"));
    page.setQuery(query);
    return page.toString(QUrl::FullyEncoded);
}

bool OmnuvSession::onProjectNetwork() const
{
    return m_tunnel->connected() && m_tunnel->membershipMatches(networkScope());
}

void OmnuvSession::copyText(const QString& text)
{
    if (auto clipboard = QGuiApplication::clipboard()) clipboard->setText(text);
}

void OmnuvSession::deleteMachine(int row, const QString& confirmed, bool unprotect,
                                 const QString& machineId)
{
    if (!signedIn() || m_ordering) return;
    // **The machine the person confirmed, found by its id** (the client audit
    // of 3 October 2026): a row is a position, and a list reordered while the
    // dialog was open can put a same-named machine — one made again under the
    // old name — where the confirmed one was.
    if (!machineId.isEmpty() && m_machines->idAt(row) != machineId) {
        row = -1;
        for (int r = 0; r < m_machines->rowCount(); r++) {
            if (m_machines->idAt(r) == machineId) { row = r; break; }
        }
        if (row < 0) {
            emit deleteFinished(false, tr("%1 is no longer listed, so nothing was deleted.").arg(confirmed));
            return;
        }
    }
    const auto id = m_machines->idAt(row);
    const auto name = m_machines->data(m_machines->index(row), MachineModel::NameRole).toString();
    if (id.isEmpty()) return;
    if (name != confirmed) {
        emit deleteFinished(false, tr("The list changed while you were deciding, so nothing was deleted. Ask again to delete %1.").arg(confirmed));
        return;
    }
    // A machine protected since the dialog opened was not named as protected
    // to the person, so Core refuses it in its own words rather than this
    // clearing it unseen.
    const bool clear = unprotect && m_machines->protectedAt(row);
    setOrdering(true);
    // **One call, by the machine's id** (the Instances redesign, section 5):
    // `DELETE /v1/instances/{id}` ends an app's deployment in the transaction
    // that removes the machine (0161), and spends its stream password with
    // it, so the list of deployments is no longer read to find one.
    removeAt(QStringLiteral("/v1/instances/%1").arg(id), name, clear);
}

void OmnuvSession::removeAt(const QString& path, const QString& name, bool unprotect)
{
    const auto context = m_context;
    auto query = projectQuery();
    if (unprotect) query += (query.isEmpty() ? QStringLiteral("?") : QStringLiteral("&")) + QStringLiteral("unprotect=true");
    auto reply = m_net.deleteResource(request(path + query, true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, name, context]() {
        reply->deleteLater();
        setOrdering(false);
        if (context != m_context) return;
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto bytes = reply->readAll();
        // 404: already gone, which is what was asked for.
        if (code == 200 || code == 202 || code == 204 || code == 404) {
            emit deleteFinished(true, tr("Deleting %1 and everything on it.").arg(name));
        } else if (code == 0) {
            emit deleteFinished(false, tr("Omnuv did not answer. Wait for the list to refresh to see whether %1 is going.").arg(name));
        } else {
            emit deleteFinished(false, refusalOf(reply, bytes));
        }
        refresh(true);
    });
}

QString OmnuvSession::signInPage() const
{
    if (m_verificationUri.isEmpty() || m_userCode.isEmpty()) return QString();
    QUrl page(m_verificationUri);
    QUrlQuery query(page);
    // QUrlQuery encodes the value itself; a code carrying `&` or a space
    // stays one value (the session test holds both).
    query.addQueryItem(QStringLiteral("code"), m_userCode);
    page.setQuery(query);
    return page.toString(QUrl::FullyEncoded);
}
