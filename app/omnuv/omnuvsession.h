// Omnuv: the signed-in session, and everything this application knows about
// the marketplace.
//
// It does two things. It signs a person in without ever asking them for a
// password — the device authorization grant, where the application shows a
// short code and a browser approves it — and it fetches the machines that
// person rents. Nothing else here talks to Omnuv.
//
// Named omnuvsession rather than session because qmake flattens object file
// names: upstream's streaming/session.cpp already claims session.o, and a
// second one links twice with a wall of duplicate-symbol errors.
//
// What it deliberately does not know: prices, providers, placement, or any
// endpoint an administrator would use. This source is published, so the
// boundary is a security property rather than a matter of taste.

#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>

#include <QString>
#include <QTimer>
#include <QDeadlineTimer>
#include <functional>

// Included rather than forward-declared: moc needs the full type to expose
// MachineModel* as a Q_PROPERTY.
#include "machinemodel.h"
#include "estate.h"
#include "appearance.h"
#include "autostart.h"
#include "tunnel.h"
#include "enrollmentjournal.h"

class OmnuvPairing;
class NvComputer;
class QJsonObject;

class OmnuvSession : public QObject
{
    Q_OBJECT

    // The deployment this client talks to: production unless another was
    // chosen, and remembered once it was.
    Q_PROPERTY(QString coreUrl READ coreUrl WRITE setCoreUrl NOTIFY coreUrlChanged)
    // **What this window can deploy** (the operator, 25 September 2026: a
    // machine is created and torn down from the client). The recipes that
    // are reached over the project network only, each with the GPU models on
    // sale when it takes one. A public recipe also needs the acceptable-use
    // policy accepted, which is the console's page, so it is not offered here.
    Q_PROPERTY(QVariantList offers READ offers NOTIFY offersChanged)
    // True while a deploy or a delete this window asked for is unanswered.
    Q_PROPERTY(bool ordering READ ordering NOTIFY orderingChanged)
    // **The deploy flow's catalogue** (the Instances redesign, step 8): Core's
    // `GET /v1/catalog/deployables`, apps then plain instances, each saying
    // whether it can be had now; and the GPU models on sale, free counts and
    // prices, from `/v1/capacity`. Empty until `loadDeployables()` answers.
    Q_PROPERTY(QVariantList deployables READ deployables NOTIFY deployablesChanged)
    Q_PROPERTY(QVariantList saleGpus READ saleGpus NOTIFY deployablesChanged)
    // Why the catalogue could not be read, in words, or "".
    Q_PROPERTY(QString deployablesProblem READ deployablesProblem NOTIFY deployablesChanged)
    // An app that serves a model its buyer chooses (`serves_models`): Core's
    // `GET /v1/llm/options`, each model with its layouts in the order the
    // form lists them, each layout said as the web says it (llm.ts). Empty
    // until `loadLlmOptions()` answers; `llmProblem` when it could not.
    Q_PROPERTY(QVariantList llmModels READ llmModels NOTIFY llmOptionsChanged)
    Q_PROPERTY(bool llmRead READ llmRead NOTIFY llmOptionsChanged)
    Q_PROPERTY(QString llmProblem READ llmProblem NOTIFY llmOptionsChanged)
    // The buyer console's address, Core's `console_url` in `/v1/me`, or ""
    // from an older Core: Console ↗ is offered only when it is known, because
    // turning the API's address into the console's is the client inventing a
    // name.
    Q_PROPERTY(QString consoleUrl READ consoleUrl NOTIFY projectsChanged)
    Q_PROPERTY(QString productionCoreUrl READ productionCoreUrl CONSTANT)
    Q_PROPERTY(bool signedIn READ signedIn NOTIFY signedInChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

    // Shown while a sign-in is waiting for the browser. Empty otherwise.
    Q_PROPERTY(QString userCode READ userCode NOTIFY pendingChanged)
    Q_PROPERTY(QString verificationUri READ verificationUri NOTIFY pendingChanged)
    // The approval page with this attempt's code already in it, which the
    // window opens by itself; empty while there is no attempt.
    Q_PROPERTY(QString signInPage READ signInPage NOTIFY pendingChanged)

    // One line, in a person's words, about what just happened. The view shows
    // it verbatim; nothing here composes a sentence out of an error code.
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString credentialWarning READ credentialWarning NOTIFY credentialWarningChanged)
    Q_PROPERTY(QString readProblem READ readProblem NOTIFY readProblemChanged)
    Q_PROPERTY(bool enrollmentCleanupBusy READ enrollmentCleanupBusy NOTIFY enrollmentChanged)
    Q_PROPERTY(QString enrollmentRecovery READ enrollmentRecovery NOTIFY enrollmentChanged)
    Q_PROPERTY(QString networkMovePrompt READ networkMovePrompt NOTIFY enrollmentChanged)

    // **The projects this person is a member of, and the one in view.**
    //
    // A buyer may belong to several, and everything else follows from which is
    // chosen: which machines are listed, which network a device joins, which
    // endpoints are theirs. Until this existed the client asked for machines
    // and networks with no project at all and took whatever came back first —
    // unambiguous only while a tenant has exactly one, which is luck rather
    // than design.
    //
    // Names and ids in step, for a view that shows one and acts on the other.
    Q_PROPERTY(QStringList projectNames READ projectNames NOTIFY projectsChanged)
    Q_PROPERTY(QStringList projectIds READ projectIds NOTIFY projectsChanged)
    Q_PROPERTY(QString projectId READ projectId WRITE selectProject NOTIFY projectsChanged)
    Q_PROPERTY(QString projectName READ projectName NOTIFY projectsChanged)

    // `/v1/me` has answered and named no project at all — an organization
    // whose last project was torn down. Nothing project-scoped can be asked
    // then, so the window says so instead of waiting on reads never made.
    Q_PROPERTY(bool noProject READ noProject NOTIFY projectsChanged)

    Q_PROPERTY(MachineModel* machines READ machines CONSTANT)

    // Everything else the window shows about the project in view: see
    // `estate.h`. Read only while the window is open, because nothing else
    // draws it.
    Q_PROPERTY(OmnuvEstate* estate READ estate CONSTANT)
    Q_PROPERTY(OmnuvTunnel* tunnel READ tunnel CONSTANT)
    Q_PROPERTY(OmnuvAutostart* autostart READ autostart CONSTANT)

    // What the operating system asked every application to look like and to
    // move like. Read-only here and everywhere: see `appearance.h`.
    Q_PROPERTY(OmnuvAppearance* appearance READ appearance CONSTANT)

public:
    // H13: where the chosen project is kept, one per Core, so a switch to
    // another Core and back keeps each one's choice.
    static QString projectSettingKey(const QString& coreUrl);
    // Whether a machine's name and user may be handed to ssh: the link
    // handlers' own rules, a DNS name and a login name. Pure, for tests.
    // ssh's host key alias for the machine at `host`: `-oHostKeyAlias=omnuv-
    // <machine id>`, or "" when the list holds no machine there (then no ssh).
    static QString hostKeyAlias(const MachineModel* machines, const QString& host);
    static bool sshTargetIsSafe(const QString& host, const QString& user);
    explicit OmnuvSession(QObject* parent = nullptr);

    // **An address named for one run, never remembered** (`--core-url` on
    // `signin` and `enrol`). It beats the saved address and `OMNUV_CORE_URL`,
    // and is not written back, so a test run against one Core cannot move a
    // device's saved choice to it. Set before the session is built.
    static void setCoreUrlOverride(const QString& url);
    // **Where a client goes when nobody said otherwise** (the operator, 25
    // September 2026: a person is never asked for the address). The flag, the
    // saved choice and `OMNUV_CORE_URL` each beat it; the window's "Switch
    // deployment…" is where a person changes it.
    static QString productionCoreUrl() { return QStringLiteral("https://api.omnuv.com"); }

    QString coreUrl() const { return m_coreUrl; }
    // An address refused at startup for not being https (H2); empty otherwise.
    QString refusedCoreUrl() const { return m_insecureCoreUrl; }
    void setCoreUrl(const QString& url);
    QString enrollmentRecovery() const;
    bool enrollmentCleanupBusy() const { return m_cleanupInFlight; }
    QString networkMovePrompt() const { return m_networkMovePrompt; }
    Q_INVOKABLE void confirmNetworkMove();
    Q_INVOKABLE void cancelNetworkMove();
    Q_INVOKABLE void revokePendingEnrollment();
    bool signedIn() const { return !m_token.isEmpty(); }
    bool busy() const { return m_busy; }
    QString userCode() const { return m_userCode; }
    QString verificationUri() const { return m_verificationUri; }
    QString signInPage() const;
    QString status() const { return m_status; }
    QString credentialWarning() const { return m_credentialWarning; }
    QString readProblem() const {
        return m_identityProblem.isEmpty() ? m_machineProblem
            : m_machineProblem.isEmpty() ? m_identityProblem : m_identityProblem + QLatin1Char('\n') + m_machineProblem;
    }
    QStringList projectNames() const { return m_projectNames; }
    QStringList projectIds() const { return m_projectIds; }
    // **Whose token this is.** `/v1/me` has always returned it and the client
    // has always thrown it away, which is how a rig signed in as one account
    // spent an afternoon reporting no machines for another's project. Empty
    // until the identity has arrived.
    QString accountEmail() const { return m_accountEmail; }
    QString projectId() const { return m_projectId; }
    bool noProject() const { return m_identityKnown && m_projectIds.isEmpty(); }
    QString projectName() const
    {
        const int at = m_projectIds.indexOf(m_projectId);
        return at >= 0 ? m_projectNames.at(at) : QString();
    }

    // Chosen by a person, and remembered. Re-reads what belongs to it rather
    // than leaving the previous project's machines on screen.
    Q_INVOKABLE void selectProject(const QString& id);

    MachineModel* machines() const { return m_machines; }
    OmnuvEstate* estate() const { return m_estate; }
    OmnuvTunnel* tunnel() const { return m_tunnel; }
    OmnuvAutostart* autostart() const { return m_autostart; }
    OmnuvAppearance* appearance() const { return m_appearance; }

    // Whether this launch should go straight to the tray instead of opening a
    // window, and it records that a launch happened.
    //
    // **Never on the first run.** A program that installs itself, starts, and
    // shows nothing is indistinguishable from malware — to a person and to a
    // scanner. The first launch opens and signs in; only later ones are
    // allowed to be quiet.
    //
    // And only when autostart is on, which is the person having asked for a
    // background program. With it off, every launch shows a window, because
    // somebody double-clicking an icon and getting nothing at all is the same
    // bad experience by a different route.
    //
    // (The honest alternative is to tag the autostart entry with a flag and
    // read it here. Upstream's parser calls `handleUnknownOptions()`, which
    // terminates the process on any argument it does not know, so that costs
    // an edit to a file outside the change budget. Not worth it for this.)
    Q_INVOKABLE bool shouldStartHidden();

    // Called by the window when it is shown or hidden, so the poll rate
    // follows whether anybody is actually looking.
    Q_INVOKABLE void setWindowVisible(bool visible);

    // Ask Core for a code, then wait for a browser to approve it. Safe to call
    // again: an unfinished attempt is abandoned first.
    Q_INVOKABLE void signIn();
    Q_INVOKABLE void cancelSignIn();
    // **Signing in here, with the account's email and password** (the
    // operator, 25 September 2026: approving in a browser is a web page, not
    // the application). Answers through `status` and `signedIn`, as `signIn`
    // does; the password is sent once and never kept.
    Q_INVOKABLE void signInWithPassword(const QString& email, const QString& password);

    // Forgets the token on this device. The token stays valid until it is
    // revoked in the console, which is where taking access back belongs.
    Q_INVOKABLE void signOut();

    // Fetch the machines. Called on start, after signing in, and on a timer.
    // `everything` also re-reads the parts of the estate that change slowly,
    // which the timer reads only every few ticks: a person who pressed
    // Refresh, or just opened the window, means all of it.
    Q_INVOKABLE void refresh(bool everything = false);
    Q_INVOKABLE void retryReads();

    // Read the recipes and the GPUs on sale into `offers`.
    Q_INVOKABLE void loadOffers();
    // Rent a machine from one of `offers`: its id, a name, and a GPU model
    // (empty for none). The answer arrives on `deployFinished`, and the
    // machine in the list on the next refresh, which this starts.
    Q_INVOKABLE void deploy(const QString& recipe, const QString& name, const QString& gpuModel, int count);
    // Take away the machine in `row` and everything on it, as one
    // `DELETE /v1/instances/{id}`: an app's deployment, its login and its GPU
    // go with the machine in Core's transaction (0161). Answers on
    // `deleteFinished`.
    //
    // `name` is the machine the person confirmed: the list refreshes under an
    // open dialog, and a row that holds another machine by now deletes
    // nothing. `unprotect` says the confirmation named the machine's
    // protection (Core's `protected`, 0195): only then, and only while the
    // machine is protected, does the delete ask Core to clear it.
    // `machineId`, when given, is the machine the dialog was opened for: the
    // row is only where it was then (3 October 2026).
    Q_INVOKABLE void deleteMachine(int row, const QString& name, bool unprotect,
                                   const QString& machineId = QString());
    QVariantList offers() const { return m_offers; }

    // Read the deploy flow's catalogue and the GPUs on sale. Against an older
    // Core with no catalogue, the recipes stand in, as `loadOffers()` reads them.
    Q_INVOKABLE void loadDeployables();
    QVariantList deployables() const { return m_deployables; }
    QVariantList saleGpus() const { return m_saleGpus; }
    QString deployablesProblem() const { return m_deployablesProblem; }

    // Read which model fits which cards (`GET /v1/llm/options`).
    Q_INVOKABLE void loadLlmOptions();
    QVariantList llmModels() const { return m_llmModels; }
    bool llmRead() const { return m_llmRead; }
    QString llmProblem() const { return m_llmProblem; }
    // Core's answer made into what the form draws, the web's llm.ts 1:1:
    // models in Core's order, each {id, display_name, weights_gb,
    // none_offered, layouts}; layouts offered first, then those that fit,
    // then the rest, fewer cards first, each {key, label, words, offered,
    // fits, choosable, split, opt_in, machines, cards, request}. `request`
    // is what `POST /v1/deploy` carries for it: `gpu` for one machine of one
    // kind of card, else `llm_layout`, with `spread: "allow"` across
    // providers. Nothing is decided here: a layout is choosable when Core
    // offers it.
    static QVariantList shapeLlmOptions(const QByteArray& answer);
    // What a person agrees to when a model is split across providers, the
    // web's CROSS_PROVIDER_WORDS.
    Q_INVOKABLE static QString crossProviderWords();

    // Why `name` would be refused for `count` instances, in Core's words
    // (`instances::valid_machine_name`: 1-48 characters, ASCII letters,
    // digits and hyphens, no hyphen at either end), or "". A batch is named
    // `<name>-1…n`, and each of those is checked.
    Q_INVOKABLE static QString nameProblem(const QString& name, int count = 1);
    // A fresh idempotency key: the deploy flow mints one when its second step
    // opens and sends it again on a retry, so a dropped answer never rents
    // a second machine.
    Q_INVOKABLE static QString newIdempotencyKey();
    // **The deploy flow's one write**: `POST /v1/deploy` with `key` as its
    // Idempotency-Key. `request` is Core's body: item {kind, id}, name,
    // count, size or custom, gpu. A refusal arrives on `deployRefused` with
    // the field Core named; success on `deployFinished(true, …)` and
    // `deployed`, which carries the instances and any one-time password.
    Q_INVOKABLE void deployItem(const QVariantMap& request, const QString& key);
    // Start, stop or restart the machine with Core's id `machineId`
    // (`action`: start, stop, reboot): Core's `/v1/instances/{id}/<action>`.
    // A destination, not a command, on Core's side; the answer arrives on
    // `actionFinished`, and the card's word on the next refresh, which this starts.
    Q_INVOKABLE void power(const QString& machineId, const QString& action);
    // **A machine group's own page** (lifecycle phase 13, which only the
    // buyer console had): Core's `/v1/instance-groups/{id}`, by the id the
    // machine view names. The answer arrives on `groupLoaded(id, view)`, in
    // `groupView`'s words, or `groupFailed(id, sentence)`.
    Q_INVOKABLE void loadGroup(const QString& groupId);
    // Cancel a group still held: `DELETE /v1/instance-groups/{id}`. Core
    // refuses once the group has committed, in its own words, which arrive
    // on `actionFinished`; the group is read again either way.
    Q_INVOKABLE void cancelGroup(const QString& groupId, const QString& name);
    // What the group sheet shows of Core's group view: its name, the phase in
    // the buyer console's words (`label`, `says`), whether it can be
    // cancelled, `k of n prepared`, how it is held (`policy`), when a hold
    // ends, why it was decided (`because`) and each member's name and word.
    static QVariantMap groupView(const QJsonObject& group);
    // The clipboard, for Copy address and Copy command.
    Q_INVOKABLE void copyText(const QString& text);
    QString consoleUrl() const { return signedIn() ? m_consoleUrl : QString(); }
    // Console ↗ for the instance with Core's id `machineId`: the console's
    // own instance page, its console panel open, by id; "" when no console is
    // known.
    Q_INVOKABLE QString consoleLinkFor(const QString& machineId) const;
    // Whether this device is on the selected project's private network now:
    // the tunnel connected, under a membership held for this project.
    Q_INVOKABLE bool onProjectNetwork() const;
    bool ordering() const { return m_ordering; }

    // Open a terminal on an ordinary machine. Returns false when no terminal
    // could be started, which the view turns into a command to copy rather
    // than into an error — a person with no terminal installed is not stuck,
    // they just have to paste one line.
    Q_INVOKABLE QString sshCommand(const QString& host, const QString& user) const;
    Q_INVOKABLE bool openTerminal(const QString& host, const QString& user);
    static bool launchTerminal(const QString& target, const QString& alias);

    // Which row of the streaming client's own host list is the machine at this
    // address, or -1.
    //
    // **This exists because the obvious keys are both wrong.** Matching on the
    // host's *name* fails in the window that matters: right after
    // `addNewHostManually` the entry exists but has not been polled, so it has
    // no name yet. Matching on the model's `details` string fails differently
    // and worse — `ComputerModel::data` builds that from `tr("Online")`,
    // `tr("Paired")` and friends, so it is localised prose, and a substring
    // search in it matches 10.200.1.5 against a host at 10.200.1.50.
    //
    // `NvComputer::manualAddress` is the address we passed in, held as
    // structured data and persisted across restarts. It is exact, it is
    // present from the moment the entry is, and it is not translated.
    //
    // The manager arrives as a QObject* because it is a QML singleton owned by
    // the engine; the row is the model's row because `ComputerModel` assigns
    // `m_Computers = getComputers()` verbatim and resets from it on every
    // structural change, so the two orders cannot drift.
    Q_INVOKABLE int hostRowFor(QObject* computerManager, const QString& address) const;

    // **The saved streaming host for this machine, and only this machine**
    // (the operator, 3 October 2026: a gaming rig re-made under its deleted
    // predecessor's name "is not answering yet" for ever). The entry Play
    // found by name was the old rig's: its identity and pinned certificate,
    // polled at a name that now answers with another host, so it never came
    // online. Each entry is remembered against the Core machine it was made
    // for; one made for another machine is taken away and Play adds afresh.
    // An entry from before this was remembered is kept if it is online now.
    Q_INVOKABLE int streamHostFor(QObject* computerManager, const QVariantMap& target);
    // The decision alone, for the test: keep the entry found by name, given
    // which machine it was made for ("" when nothing was recorded), this
    // machine's id, and whether the entry is online now.
    static bool keepStreamHost(const QString& madeFor, const QString& machine, bool online);
    Q_INVOKABLE void rememberStreamHost(QObject* computerManager, const QVariantMap& target);

    // **Pairing, without anybody typing four digits into anything.**
    //
    // Call this straight after ComputerModel::pairComputer() for the same
    // machine, with the same PIN. It finds the deployment the machine came
    // from, collects the one-time login that machine minted for its own
    // streaming host, and hands the PIN over with it. The view shows its
    // dialog only if this fails.
    //
    // The order matters and is the machine's rather than ours: the identifier
    // a PIN is addressed to does not exist until the client's own pairing
    // request is waiting. See `pairing.cpp`.
    //
    // Cancellation suppresses obsolete delivery callbacks. Upstream reports
    // handshake completion separately, with the host identity.
    Q_INVOKABLE QVariantMap connectionTarget(int row) const;
    Q_INVOKABLE int targetRow(const QVariantMap& target) const;
    // The WxH@fps a Play last launched a machine's app with (2 October 2026),
    // so a changed shape restarts a running Desktop rather than resuming it.
    // QSettings here rather than QtCore's Settings in QML: the Windows bundle
    // carries no QtCore QML module, and the import blanked the whole view.
    Q_INVOKABLE QString launchedShape(const QString& machineId) const;
    Q_INVOKABLE void setLaunchedShape(const QString& machineId, const QString& shape);
    Q_INVOKABLE void deliverPin(const QVariantMap& target, const QString& pin);
    // Ends a pairing attempt. `delivered` only when the whole pairing worked,
    // which the view learns last: then Core spends the login. Every other
    // ending releases the claim and keeps the login for the next attempt
    // (BUYER-11).
    Q_INVOKABLE void finishPairing(bool delivered = false);
    Q_INVOKABLE void watchPairing(QObject* manager);

    // **Pairing by certificate** (omnuv's docs/plans/pairing-by-certificate.md,
    // phase 4). GameStream pairing only trades two certificates, and Core
    // already holds an authenticated channel to both ends, so they travel
    // through it: this device's certificate is registered with Core, Core sends
    // it to every streaming machine of the project, and the machine's own
    // converger writes it into Sunshine's paired list. Play then asks Core for
    // the machine's certificate and saves the host as paired. No PIN, no
    // login. Only public certificates move; each private key stays put.
    //
    // Registered once per device and Core, and again on every Play (the same
    // certificate again changes nothing at Core).
    void registerStreamCertificate(bool force = false);
    // **This device, by id.** The membership's, when the device joined
    // signed in; otherwise the one a join with a setup key learned from
    // Core's key-info before spending the key (TODO 5c, 5f): a key join
    // records no membership. Empty when neither is known.
    QString thisDeviceId() const;
    // The Core this process talks to before any session settles it: the
    // run's override, the saved address, OMNUV_CORE_URL, else production.
    static QString configuredCoreUrl();
    // Where a key join keeps the device id it learned, per Core.
    static QString keyDeviceSetting(const QString& coreUrl);
    // Asks Core for the machine's streaming identity and, when Sunshine
    // already admits this device, pins its certificate on the saved host.
    // Answers with streamIdentityAnswered(address, adopted); not adopted means
    // pair as before (an older Core, agent or image answers 404).
    Q_INVOKABLE void adoptStreamIdentity(QObject* computerManager, const QVariantMap& target);
    enum class Adoption { Adopted, Wait, No };
    // The decision alone, for the test: what Core answered, against the saved
    // host it would be pinned on.
    static Adoption adoptIdentity(NvComputer* computer, int status, const QJsonObject& answer);



signals:
    void hostPairingFinished(const QString& address, const QVariant& error);
    void connectionContextChanged();
    void projectsChanged();
    void coreUrlChanged();
    void signedInChanged();
    void busyChanged();
    void pendingChanged();
    void statusChanged();
    void credentialWarningChanged();
    void readProblemChanged();
    void enrollmentChanged();
    void offersChanged();
    void orderingChanged();
    // `ok` and one sentence for the person. On a request that went unanswered
    // `ok` is false and the sentence says to look before asking again: a
    // deploy rents a machine, so a blind retry can rent two.
    void deployFinished(bool ok, const QString& message);
    void deleteFinished(bool ok, const QString& message);
    void deployablesChanged();
    void llmOptionsChanged();
    void actionFinished(bool ok, const QString& message);
    // A group read for its sheet: `groupView`'s words, or why it was not.
    void groupLoaded(const QString& groupId, const QVariantMap& view);
    void groupFailed(const QString& groupId, const QString& message);
    // Core's refusal of a deploy: its sentence, the code a client branches on
    // and the field it is about ("" when it names none).
    void deployRefused(const QString& field, const QString& code, const QString& message);
    // What a deploy made: [{id, name, deployment_id, console_password}].
    void deployed(const QVariantList& instances);

    // The machine took the code. Whether the pairing then completed is
    // ComputerModel::pairingCompleted's answer; this only says the delivery
    // arrived.
    void pairingSucceeded();

    // `why` is one sentence for the person, already in their words. `detail`
    // is the machine-shaped remainder the view folds away behind a disclosure
    // — a status, an API message — and never shows on its own.
    void pairingFailed(const QString& why, const QString& detail);

    // The certificate route's answer for the host at `address`: adopted, or
    // not, and the view pairs as before.
    void streamIdentityAnswered(const QString& address, bool adopted);

private:
    friend class OmnuvSessionTest;
    void invalidateContext();
    quint64 m_context = 0;
    // Entries being deleted (deleteHost finishes on a worker thread), which
    // hostRowFor must not find again in the meantime.
    QSet<QString> m_staleHosts;
    quint64 m_identityRequest = 0;
    // Pairing by certificate: the device and Core last registered with, and
    // the scope of the one identity question in flight.
    QString m_streamCertificateFor;
    QPointer<QObject> m_adoptScope;
    void askStreamIdentity(NvComputer* computer, QObject* computerManager, const QVariantMap& target, int triesLeft);
    quint64 m_machineRequest = 0;
    quint64 m_authAttempt = 0;
    bool m_pollPending = false;
    // When the pending sign-in code stops being worth polling for: Core's
    // own expires_in. A poll that fails in passing is retried until then (H20).
    QDeadlineTimer m_codeDeadline;

    // Answers the tunnel's needsKey(): asks Core for a one-time enrolment key
    // for this device, then hands it back.
    void fetchDeviceKey();
    QString tunnelServiceProblem(const QString& consequence) const;
    void leaveNetwork(bool askCore);
    void updateNetworkScope();
    void observeEnrollment();
    bool m_membershipCheckDue = false, m_membershipReadPending = false;
    void reconcileNetworkMembership();
    QJsonObject networkScope() const;
    QJsonObject pendingEnrollment() const;
    OmnuvEnrollmentJournal m_enrollmentJournal {qEnvironmentVariableIsSet("OMNUV_FIXTURE_URL")};
    QJsonObject m_networkScope;
    QString m_accountId, m_networkMovePrompt, m_networkMoveRevision, m_authorizedMoveRevision;
    quint64 m_networkMoveContext = 0, m_enrollmentRequest = 0;
    bool m_observingEnrollment = false, m_cleanupInFlight = false;

    // The second half of deliverPin(): claim the streaming login for this
    // bounded attempt. Separate because `waiting` is a normal
    // answer that is asked again, not a failure.
    void collectStreamLogin(const QVariantMap& target, const QString& pin, int triesLeft);
    QObject* m_pairScope = nullptr;
    QPointer<QObject> m_pairManager;
    QString m_claimAttempt;
    QString m_claimDeployment;
    void acceptToken(const QString& token);
    QVariantList m_offers;
    QString m_consoleUrl;
    QVariantList m_deployables;
    QVariantList m_saleGpus;
    QString m_deployablesProblem;
    QVariantList m_llmModels;
    bool m_llmRead = false;
    QString m_llmProblem;
    bool m_ordering = false;
    void setOrdering(bool ordering);
    void removeAt(const QString& path, const QString& name, bool unprotect = false);

    void poll();
    void collect();
    void setStatus(const QString& text);
    void setBusy(bool busy);
    void clearPending();
    QNetworkRequest request(const QString& path, bool authenticated) const;
    QNetworkRequest requestAt(const QString& base, const QString& path, bool authenticated) const;
    // H12: move to the address Core names as its own, once it answers there
    // for the same account.
    void considerCanonicalCore(const QString& named);
    bool m_canonicalProbe = false;

    // Where the token lives. The same file the `omnuv-connect` command writes,
    // so signing in once serves both front ends of the same product.
    //
    // Where it actually lives is `credentials.h`: Credential Manager on
    // Windows, a 0600 file where that is not implemented. This used to be a
    // plain file everywhere, described here as "the one thing about the client
    // that should be revisited before release" — residency is what made that
    // urgent, because a widget holds a token across reboots rather than for
    // the minutes an application is open.
    void loadToken();
    // The one door to QSettings for what a session remembers, shut in a
    // fixture session — see the constructor.
    void remember(const QString& key, const QString& value);
    const bool m_fixture = qEnvironmentVariableIsSet("OMNUV_FIXTURE_URL");
    void saveToken(const QString& token);
    void setCredentialWarning(const QString& warning);
    void setReadProblem(bool identity, const QString& problem);
    QString m_credentialWarning, m_identityProblem, m_machineProblem;
    std::function<bool(const QString&)> m_storeToken;
    std::function<bool()> m_clearToken;

    QNetworkAccessManager m_net;
    MachineModel* m_machines;
    OmnuvEstate* m_estate;
    bool m_windowVisible = true;
    OmnuvTunnel* m_tunnel;
    OmnuvAutostart* m_autostart;
    OmnuvAppearance* m_appearance;
    OmnuvPairing* m_pairing;
    // Held rather than re-fetched: every request that names a project reads
    // `m_projectId`, and a list that arrives once per sign-in does not need to
    // arrive again per call.
    void fetchIdentity();
    QString projectQuery() const;

    QStringList m_projectNames;
    QStringList m_projectIds;
    QString m_accountEmail;
    bool m_identityKnown = false;
    bool m_identityPending = false;

    // Revoked in the console, or expired: forget the token and say so.
    void accessTakenBack();
    QString m_projectId;

    QTimer m_pollTimer;
    QTimer m_refreshTimer;

    QString m_coreUrl;
    // True while the address came from `setCoreUrlOverride`: nothing then
    // writes it to the saved settings.
    bool m_coreUrlOverridden = false;
    // An address refused at startup for not being https (H2), kept only to
    // say so when somebody tries to sign in.
    QString m_insecureCoreUrl;
    // The origin this session's token is read from and written to.
    QString tokenOrigin() const;
    void rememberProject();
    QString m_token;
    QString m_deviceCode;
    QString m_userCode;
    QString m_verificationUri;
    QString m_status;
    bool m_busy = false;
};
