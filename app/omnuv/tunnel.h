// Omnuv: the private network this device joins to reach machines by name.
//
// The implementation underneath is a third party's, running in a service of
// ours: `onvtunneld` is NetBird's own client hosted in a small daemon that
// owns the WireGuard adapter. This class asks it to join, to resume or for its
// state over a local socket, and reports one line.
//
// **Why a service.** Measured on 16 September: creating the adapter needs
// administrator rights, so the same code that joins in about twenty seconds
// from an elevated session hangs for ninety and dies with `context deadline
// exceeded` in the ordinary session the client starts in at login. The choice
// was between a UAC prompt every time somebody logs in and a privileged
// helper, and every WireGuard-family client on Windows answers it the same
// way. The daemon also means the machine is on its network *before* anyone
// logs in, and stays on it after the window is closed.
//
// Its name never appears on screen. A person joined *their Omnuv network*;
// which implementation carries the packets is not a thing they chose or should
// have to learn.

#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>
#include <functional>

#include "traystate.h"

class OmnuvTunnel : public QObject
{
    Q_OBJECT
    friend class OmnuvSessionTest;

    // False when the service is not answering — not installed, not started,
    // or wedged. The view then says so rather than showing a button that
    // cannot work.
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)

    // One line, in a person's words. "Connected", "Not joined yet", or what
    // went wrong.
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString operationError READ operationError NOTIFY changed)

    // This device's address on the project network, when it has one.
    Q_PROPERTY(QString address READ address NOTIFY changed)

    // **Whether this device may ask its router to open a port** for the
    // private network (the service's `portmap-v1`, 4 October 2026). A direct
    // path needs only one reachable end; when neither is, the stream goes
    // through a relay. The service keeps the choice, off until the owner
    // turns it on. Known is false when the service cannot be asked — an
    // older one, or none — and the switch is then not offered.
    Q_PROPERTY(bool portMappingKnown READ portMappingKnown NOTIFY portMappingChanged)
    Q_PROPERTY(bool portMappingAllowed READ portMappingAllowed NOTIFY portMappingChanged)
    // What the router did, in a person's words.
    Q_PROPERTY(QString portMappingState READ portMappingState NOTIFY portMappingChanged)

public:
    // Whether the process at the other end of the tunnel socket is the one
    // this device installed: root on Unix, or, only on a development socket
    // (ONV_TUNNEL_DIR), also this same user. Pure, so it can be tested; the
    // kernel supplies `peerUid`. Windows asks for LocalSystem instead.
    static bool trustedPeerUid(long peerUid, long selfUid, bool developmentSocket);

    explicit OmnuvTunnel(QObject* parent = nullptr);
    ~OmnuvTunnel() override;

    bool available() const { return m_available; }
    bool connected() const { return m_reading == omnuv::Reading::Pass; }
    bool busy() const { return m_busy; }
    // A join the daemon accepted and nobody has yet seen finish: it will land
    // on the network it named whatever the window does next (H14).
    bool joinInFlight() const { return m_busy && m_joinDispatched; }
    QString state() const { return m_state; }
    QString operationError() const { return m_operationError; }
    void clearOperationError();
    void setScope(const QJsonObject& scope);
    bool readMembership();
    QJsonObject membership() const { return m_membership; }
    QString membershipRevision() const { return m_membershipRevision; }
    bool hasIdentity() const { return m_hasIdentity; }
    bool membershipSupported() const { return m_membershipSupported; }
    bool membershipVerified() const { return m_membershipVerified; }
    // Whether anything answered the last membership read. Nothing answering
    // is a service that is not running; an answer that cannot be read is an
    // older service (H25). The two need different remedies.
    bool serviceAnswered() const { return m_serviceAnswered; }
    void beginOperation(const QString& why);
    bool membershipMatches(const QJsonObject& scope) const;
    void resumeMembership(const QJsonObject& membership);
    void enrolMembership(const QString& managementUrl, const QString& setupKey,
                         const QJsonObject& membership, const QString& expectedRevision);
    bool stopMembership(const QJsonObject& membership, const QString& observedRevision = {});

    QString address() const { return m_address; }

    bool portMappingKnown() const { return m_portMappingKnown; }
    bool portMappingAllowed() const { return m_portMappingAllowed; }
    QString portMappingState() const { return m_portMappingState; }
    // Ask the service for the choice and the router's answer.
    Q_INVOKABLE void readPortMapping();
    // The owner's choice. The service restarts a running tunnel when it
    // changes what the tunnel runs with, so a "no" closes the port now.
    Q_INVOKABLE void setPortMappingAllowed(bool allowed);
    // The service's view, as a sentence. Pure, so it can be tested.
    static QString describePortMapping(const QJsonObject& view);

    // The same fact as `connected()`, with the third answer this class used to
    // throw away.
    //
    // **A status that could not be read and a device that is off the network
    // were the same answer until today**, and that is the watcher defect in
    // its purest form: the old implementation killed `netbird status` at a
    // timeout, read nothing, and rendered "nothing" as the definite sentence
    // "This device is not on your network yet." A probe that could not run
    // reported a reading, and the reading was believed.
    //
    //   Pass     the service says the tunnel is up
    //   Fail     the service says it is not, and can say why
    //   Unknown  no service, or a join still in flight — nothing to report
    omnuv::Reading reading() const { return m_reading; }

    // When that reading was taken. Invalid before the first one, which renders
    // as nothing rather than as "just now".
    QDateTime takenAt() const { return m_takenAt; }

    // Re-read the service's own state. The only source of truth about whether
    // this device is on the network.
    Q_INVOKABLE void check();

    // Bring an already-enrolled device back up, and do nothing at all if it
    // has never enrolled.
    //
    // **This is what runs at startup, and the difference from join() is the
    // whole reason it exists.** `join()` answers "this person asked to be on
    // the network": when there is no identity it emits needsKey(), the session
    // fetches a one-time key, and a peer is created. Doing that automatically
    // would put every device that ever opened this application onto the
    // buyer's network without anyone asking — so the automatic path is the one
    // that can only ever *restore* something that already exists.
    Q_INVOKABLE void resume();

    // Put this device on the network. Brings an already-enrolled one back up;
    // emits needsKey() when it has no identity yet.
    Q_INVOKABLE void join();

    // Enrol with a one-time key, in answer to needsKey().
    void enrol(const QString& managementUrl, const QString& setupKey);

    // Stop waiting, and say why. For when a key could not be had.
    void giveUp(const QString& why);

    // Poll while a view is open; stop when it is not.
    Q_INVOKABLE void watch(bool on);
    void poll();

signals:
    void changed();

    // This device has never enrolled and needs a one-time key.
    void needsKey();
    void polled();
    void observationExpired();
    void portMappingChanged();

private:
    // **The poll's I/O, apart from what it means (24 September 2026).** The
    // timer's poll runs `fetch` on a pool thread and `apply` back on this one,
    // so a daemon slow to answer no longer holds the window still for up to
    // 2.6 s a request. `check()` stays synchronous: user actions and the
    // tests read its result on the next line.
    using Ask = std::function<QString(const QString&)>;
    struct Polled { QString membership; QString state; };
    static QString askMembership(const Ask& ask, const QString& core);
    static Polled fetch(const Ask& ask, const QString& core);
    bool applyMembership(const QString& reply);
    void apply(const Polled& polled);
    bool m_pollInFlight = false;
    // Bumped by every synchronous check; a poll dispatched before one is
    // older than what that check found, and is dropped.
    quint64 m_generation = 0;

    void set(bool available, omnuv::Reading reading, const QString& state, const QString& address);
    void setBusy(bool busy);
    bool m_joinDispatched = false;
    void setOperationError(const QString& why);

    // A start the service refused, reported in the service's words when it
    // gave any.
    void fail(const QString& reply, const QString& fallback);

    // The poll runs while a view is watching **or** while a start is in
    // flight. The second half is not an optimisation: a resume at startup
    // happens with no view open, and without it the outcome of that start is
    // never observed — the state stays at whatever the first reading said and
    // the device is silently off the network.
    void updatePolling();

    // This device's address, read from the operating system rather than from
    // the service — with a real WireGuard adapter the embed API exposes
    // neither a status nor an address. See the note in tunnel.cpp.

    QJsonObject m_scope, m_membership, m_membershipSnapshot;
    QString m_membershipRevision;
    bool m_hasIdentity = false, m_membershipSupported = false, m_membershipVerified = false, m_legacyAction = false;
    bool m_serviceAnswered = false;
    bool m_waitingForKey = false;
    std::function<QString(const QString&)> m_request;
    QTimer m_timer;
    QTimer m_operationDeadline;
    bool m_watching = false;
    // A refused identity asks for a key once per request, never once per poll
    // — and only when somebody asked to join, so that revoking a device is not
    // undone by the device itself at its next start. See check().
    bool m_askedForKey = false;
    bool m_userAsked = false;
    bool m_available = false;
    omnuv::Reading m_reading = omnuv::Reading::Unknown;
    bool m_busy = false;
    QString m_state;
    QString m_operationError;
    QString m_address;
    QDateTime m_takenAt;
    bool m_portMappingKnown = false, m_portMappingAllowed = false;
    QString m_portMappingState;
};
