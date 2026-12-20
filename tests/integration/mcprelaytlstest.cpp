// SPDX-License-Identifier: GPL-2.0-or-later

#include "testglobal.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include "client.h"
#include "clientsettings.h"
#include "core.h"
#include "coreaccountmodel.h"
#include "coreconnection.h"
#include "coremcptokenmanager.h"
#include "integrationtestsupport.h"
#include "mcpserver.h"
#include "remotepeer.h"

namespace {
constexpr int startupTimeoutMs{15000};
constexpr int shutdownTimeoutMs{5000};
constexpr int coreLifetimeMs{60000};
const QString fixtureUser = QStringLiteral("tls-relay-test");
const QString fixtureNetwork = QStringLiteral("DisposableTlsRelayNetwork");

QString fixturePath(const QString& file)
{
    return QDir(qEnvironmentVariable("QUASSEL_RELAY_FIXTURE")).filePath(file);
}

class DisposablePreferences
{
public:
    DisposablePreferences()
    {
        QCoreApplication::setOrganizationDomain(
            QStringLiteral("org.quassel-irc.tls-relay-test.%1").arg(QUuid::createUuid().toString(QUuid::Id128)));
    }

    ~DisposablePreferences()
    {
#ifdef Q_OS_MACOS
        for (const auto& app : {Quassel::buildInfo().clientApplicationName, Quassel::buildInfo().coreApplicationName}) {
            QSettings settings(QCoreApplication::organizationDomain(), app);
            settings.clear();
            settings.sync();
            EXPECT_EQ(settings.status(), QSettings::NoError);
        }
#endif
    }
};
}

TEST(McpRelayTlsTest, forwardsMcpOverAuthenticatedCoreConnection)
{
    const auto openssl = QStandardPaths::findExecutable(QStringLiteral("openssl"));
    if (openssl.isEmpty() || !QSslSocket::supportsSsl())
        GTEST_SKIP() << "The TLS relay test requires the OpenSSL command and Qt TLS support.";

    QTemporaryDir fixture;
    ASSERT_TRUE(fixture.isValid());
    const auto cert = fixture.filePath("cert.pem");
    const auto key = fixture.filePath("key.pem");
    QProcess certificateGenerator;
    certificateGenerator.start(openssl, {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                                         "-subj", "/CN=127.0.0.1", "-keyout", key, "-out", cert});
    ASSERT_TRUE(certificateGenerator.waitForFinished(startupTimeoutMs));
    ASSERT_EQ(certificateGenerator.exitCode(), 0) << certificateGenerator.readAllStandardError().constData();

    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("QUASSEL_MCP_TOKEN");
    env.remove("GTEST_TOTAL_SHARDS");
    env.remove("GTEST_SHARD_INDEX");
    env.remove("GTEST_SHARD_STATUS_FILE");
    env.remove("GTEST_REPEAT");
    env.insert("TMPDIR", fixture.path());
#ifdef Q_OS_WIN
    env.insert("TEMP", fixture.path());
#endif
    env.insert("QUASSEL_RELAY_FIXTURE", fixture.path());
    env.insert("QUASSEL_RELAY_PASSWORD", QUuid::createUuid().toString(QUuid::Id128));

    ASSERT_TRUE(QDir(fixture.path()).mkdir("core"));
    ASSERT_TRUE(QDir(fixture.path()).mkdir("client"));
    const auto executable = QCoreApplication::applicationFilePath();
    QProcess core;
    core.setProcessChannelMode(QProcess::MergedChannels);
    env.insert("QUASSEL_RELAY_TEST_ROLE", "core");
    core.setProcessEnvironment(env);
    core.start(executable, {"--gtest_filter=McpRelayTlsProcess.core", "--configdir", fixture.filePath("core"),
                            "--listen", "127.0.0.1", "--port", "0", "--tls-cert", cert, "--tls-key", key,
                            "--mcp-client-passthrough"});
    ASSERT_TRUE(core.waitForStarted());
    QFile stop(fixture.filePath("stop"));
    const auto stopCore = qScopeGuard([&] {
        if (core.state() != QProcess::NotRunning) {
            if (stop.open(QIODevice::WriteOnly))
                stop.close();
            if (!core.waitForFinished(shutdownTimeoutMs)) {
                core.kill();
                core.waitForFinished(shutdownTimeoutMs);
            }
        }
    });

    const auto ready = fixture.filePath("ready.json");
    QDeadlineTimer deadline(startupTimeoutMs);
    while (!QFile::exists(ready) && core.state() != QProcess::NotRunning && !deadline.hasExpired())
        QTest::qWait(25);
    ASSERT_TRUE(QFile::exists(ready)) << core.readAll().constData();

    QProcess client;
    client.setProcessChannelMode(QProcess::MergedChannels);
    env.insert("QUASSEL_RELAY_TEST_ROLE", "client");
    client.setProcessEnvironment(env);
    client.start(executable, {"--gtest_filter=McpRelayTlsProcess.client", "--configdir", fixture.filePath("client"),
                              "--mcp-passthrough-port", "0"});
    ASSERT_TRUE(client.waitForStarted());
    if (!client.waitForFinished(2 * startupTimeoutMs)) {
        client.kill();
        client.waitForFinished(shutdownTimeoutMs);
        FAIL() << "The Client worker timed out. " << client.readAll().constData();
    }
    ASSERT_EQ(client.exitStatus(), QProcess::NormalExit) << client.readAll().constData();
    ASSERT_EQ(client.exitCode(), 0) << client.readAll().constData();
    EXPECT_TRUE(QFile::exists(fixture.filePath("client-completed"))) << client.readAll().constData();

    ASSERT_TRUE(stop.open(QIODevice::WriteOnly));
    stop.close();
    ASSERT_TRUE(core.waitForFinished(shutdownTimeoutMs)) << core.readAll().constData();
    ASSERT_EQ(core.exitStatus(), QProcess::NormalExit) << core.readAll().constData();
    EXPECT_EQ(core.exitCode(), 0) << core.readAll().constData();
}

TEST(McpRelayTlsTest, startsDirectMcpWithoutAnIrcClientListener)
{
    QTemporaryDir fixture;
    ASSERT_TRUE(fixture.isValid());
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("QUASSEL_MCP_TOKEN");
    env.remove("GTEST_TOTAL_SHARDS");
    env.remove("GTEST_SHARD_INDEX");
    env.remove("GTEST_SHARD_STATUS_FILE");
    env.remove("GTEST_REPEAT");
    env.insert("QUASSEL_RELAY_TEST_ROLE", "direct");

    QProcess worker;
    worker.setProcessChannelMode(QProcess::MergedChannels);
    worker.setProcessEnvironment(env);
    worker.start(QCoreApplication::applicationFilePath(),
                 {"--gtest_filter=McpRelayTlsProcess.direct", "--configdir", fixture.path(), "--mcp",
                  "--mcp-listen", "127.0.0.1", "--mcp-port", "0"});
    if (!worker.waitForFinished(startupTimeoutMs)) {
        worker.kill();
        worker.waitForFinished(shutdownTimeoutMs);
        FAIL() << "The monolithic Core worker did not finish. " << worker.readAll().constData();
    }
    ASSERT_EQ(worker.exitStatus(), QProcess::NormalExit);
    ASSERT_EQ(worker.exitCode(), 0) << worker.readAll().constData();
    EXPECT_TRUE(worker.readAll().contains("[       OK ] McpRelayTlsProcess.direct"));
}

TEST(McpRelayTlsProcess, direct)
{
    if (qEnvironmentVariable("QUASSEL_RELAY_TEST_ROLE") != "direct")
        GTEST_SKIP();

    DisposablePreferences preferences;
    test::QuasselTestSupport::ensureInitialized(Quassel::Monolithic);
    ASSERT_FALSE(Quassel::isOptionSet("port"));
    Core core;
    core.init();
    ASSERT_TRUE(Core::mcpEndpointUrls().isEmpty());
    ASSERT_TRUE(Core::setup(fixtureUser, QUuid::createUuid().toString(QUuid::Id128),
                            "SQLite", {}, "Database", {}).isEmpty());
    const auto endpoints = Core::mcpEndpointUrls();
    ASSERT_EQ(endpoints.size(), 1);
    const QUrl endpoint(endpoints.first());
    EXPECT_EQ(endpoint.host(), QStringLiteral("127.0.0.1"));
    EXPECT_EQ(endpoint.path(), QStringLiteral("/mcp"));
    EXPECT_GT(endpoint.port(), 0);
}

TEST(McpRelayTlsProcess, core)
{
    if (qEnvironmentVariable("QUASSEL_RELAY_TEST_ROLE") != "core")
        GTEST_SKIP();

    DisposablePreferences preferences;
    test::QuasselTestSupport::ensureInitialized(Quassel::CoreOnly);
    ASSERT_EQ(Quassel::optionValue("listen"), QStringLiteral("127.0.0.1"));
    ASSERT_EQ(Quassel::optionValue("port"), QStringLiteral("0"));
    ASSERT_TRUE(Quassel::isOptionSet("configdir"));
    Core core;
    core.init();
    ASSERT_TRUE(Core::setup(fixtureUser, qEnvironmentVariable("QUASSEL_RELAY_PASSWORD"),
                            "SQLite", {}, "Database", {}).isEmpty());
    const auto user = Core::getUserId(fixtureUser);
    ASSERT_TRUE(user.isValid());
    NetworkInfo network;
    network.networkName = fixtureNetwork;
    ASSERT_TRUE(Core::createNetwork(user, network));

    CoreMcpTokenManager tokens(user);
    QSignalSpy created(&tokens, &McpTokenManager::tokenCreated);
    tokens.requestCreateToken("Disposable relay token", static_cast<uint32_t>(McpTokenScope::Read), 1);
    ASSERT_EQ(created.size(), 1);
    const auto token = created.front().at(2).toString();
    ASSERT_FALSE(token.isEmpty());

    ASSERT_NE(core.mcpServer(), nullptr);
    ASSERT_FALSE(core.mcpServer()->isListening());
    quint16 port = 0;
    for (const auto* listener : core.findChildren<QTcpServer*>()) {
        if (listener->isListening() && listener->serverAddress() == QHostAddress::LocalHost)
            port = listener->serverPort();
    }
    ASSERT_GT(port, 0);
    QSaveFile ready(fixturePath("ready.json"));
    ASSERT_TRUE(ready.open(QIODevice::WriteOnly));
    const auto payload = QJsonDocument(QJsonObject{{"port", port}}).toJson(QJsonDocument::Compact);
    ASSERT_EQ(ready.write(payload), payload.size());
    ASSERT_TRUE(ready.commit());

    const auto stop = fixturePath("stop");
    QDeadlineTimer deadline(coreLifetimeMs);
    while (!QFile::exists(stop) && !deadline.hasExpired())
        QTest::qWait(25);
    EXPECT_TRUE(QFile::exists(stop));
}

namespace {
void verifyRepeatedCoreReconnect(Client& client, AccountId accountId)
{
    auto* connection = Client::coreConnection();
    CoreAccountSettings accountSettings;
    QSignalSpy connected(&client, &Client::connected);
    const auto uuid = connection->currentAccount().uuid();
    ASSERT_FALSE(uuid.isNull());
    ASSERT_EQ(accountSettings.lastSuccessfulAccount(), uuid);

    CoreAccount otherAccount;
    otherAccount.setAccountName("Different Startup Core");
    const auto otherAccountId = Client::coreAccountModel()->createOrUpdateAccount(otherAccount);
    accountSettings.setAutoConnectOnStartup(false);
    accountSettings.setAutoConnectToFixedAccount(true);
    accountSettings.setAutoConnectAccount(otherAccountId);

    QSignalSpy disconnected(&client, &Client::disconnected);
    for (int attempt = 0; attempt < 3; ++attempt) {
        disconnected.clear();
        connected.clear();
        connection->disconnectFromCore();
        ASSERT_TRUE(!disconnected.isEmpty() || disconnected.wait(shutdownTimeoutMs));
        ASSERT_EQ(connection->state(), CoreConnection::Disconnected);

        ASSERT_TRUE(connection->connectToLastCore());
        EXPECT_FALSE(connection->connectToLastCore());
        EXPECT_FALSE(connection->connectToCore(otherAccountId));
        ASSERT_TRUE(Client::isConnected() || connected.wait(startupTimeoutMs));
        EXPECT_EQ(connection->state(), CoreConnection::Synchronized);
        EXPECT_EQ(connection->currentAccount().accountId(), accountId);
        EXPECT_EQ(accountSettings.lastSuccessfulAccount(), uuid);
    }
}

void verifyRemovedCoreIsNotReused(Client& client, AccountId accountId)
{
    auto* connection = Client::coreConnection();
    QSignalSpy disconnected(&client, &Client::disconnected);
    connection->disconnectFromCore();
    ASSERT_TRUE(!disconnected.isEmpty() || disconnected.wait(shutdownTimeoutMs));
    auto* model = Client::coreAccountModel();
    model->removeAccount(accountId);
    model->save();
    ASSERT_EQ(model->createOrUpdateAccount(CoreAccount{}), accountId);
    EXPECT_FALSE(connection->connectToLastCore());
    EXPECT_EQ(connection->state(), CoreConnection::Disconnected);
}

void verifyNetworkCreation(Client& client, bool legacyCore)
{
    const auto existingIds = Client::networkIds();
    ASSERT_FALSE(existingIds.isEmpty());
    const auto* existing = Client::network(existingIds.front());
    ASSERT_NE(existing, nullptr);

    NetworkInfo info;
    info.networkId = NetworkId(-1);
    info.networkName = legacyCore ? "Disposable Legacy Core Network" : "Disposable DALnet Configuration";
    info.identity = existing->identity();
    Network::Server server;
    server.host = "irc.example.org";
    server.port = 6697;
    server.useSsl = true;
    server.sslVerify = true;
    info.serverList << server;

    QSignalSpy created(&client, &Client::networkCreated);
    Client::createNetwork(info);
    ASSERT_TRUE(!created.isEmpty() || created.wait(shutdownTimeoutMs));
    ASSERT_EQ(created.size(), 1);
    const auto networkId = created.front().front().value<NetworkId>();
    ASSERT_TRUE(networkId.isValid());
    const auto* network = Client::network(networkId);
    ASSERT_NE(network, nullptr);
    QSignalSpy initialized(network, &SyncableObject::initDone);
    ASSERT_TRUE(network->isInitialized() || initialized.wait(shutdownTimeoutMs));
    EXPECT_EQ(network->networkName(), info.networkName);
    EXPECT_EQ(network->serverList(), info.serverList);
    if (legacyCore) {
        EXPECT_EQ(network->codecForServer(), Network::defaultCodecForServer());
        EXPECT_EQ(network->codecForEncoding(), Network::defaultCodecForEncoding());
        EXPECT_EQ(network->codecForDecoding(), Network::defaultCodecForDecoding());

        auto update = network->networkInfo();
        update.codecForServer = "ISO-8859-15";
        Client::updateNetwork(update);
        QTRY_COMPARE(network->codecForServer(), QByteArray("ISO-8859-15"));

        update.codecForServer.clear();
        update.codecForEncoding.clear();
        update.codecForDecoding = "UTF-8";
        Client::updateNetwork(update);
        QTRY_COMPARE(network->codecForDecoding(), QByteArray("UTF-8"));
        QTRY_COMPARE(network->codecForServer(), Network::defaultCodecForServer());
        EXPECT_EQ(network->codecForEncoding(), Network::defaultCodecForEncoding());
    }
    else {
        EXPECT_TRUE(network->codecForServer().isEmpty());
        EXPECT_TRUE(network->codecForEncoding().isEmpty());
        EXPECT_TRUE(network->codecForDecoding().isEmpty());
    }
}

void verifyDefaultCodecCompatibility(Client& client)
{
    ASSERT_TRUE(Client::isCoreFeatureEnabled(Quassel::Feature::DefaultNetworkCodecs));
    ASSERT_NO_FATAL_FAILURE(verifyNetworkCreation(client, false));

    auto* peer = Client::coreConnection()->peer().data();
    const auto currentFeatures = peer->features();
    auto legacyFeatures = currentFeatures.toStringList();
    ASSERT_TRUE(legacyFeatures.removeOne("DefaultNetworkCodecs"));
    peer->setFeatures(Quassel::Features(legacyFeatures, currentFeatures.toLegacyFeatures()));
    ASSERT_NO_FATAL_FAILURE(verifyNetworkCreation(client, true));
    peer->setFeatures(currentFeatures);
}
}

TEST(McpRelayTlsProcess, client)
{
    if (qEnvironmentVariable("QUASSEL_RELAY_TEST_ROLE") != "client")
        GTEST_SKIP();

    DisposablePreferences preferences;
    test::QuasselTestSupport::ensureInitialized(Quassel::ClientOnly);
    const auto certs = QSslCertificate::fromPath(fixturePath("cert.pem"));
    ASSERT_EQ(certs.size(), 1);
    QFile ready(fixturePath("ready.json"));
    ASSERT_TRUE(ready.open(QIODevice::ReadOnly));
    const auto config = QJsonDocument::fromJson(ready.readAll()).object();

    Client client(test::QuasselTestSupport::createTestUi());
    auto* connection = Client::coreConnection();
    QObject::connect(connection, &CoreConnection::handleSslErrors, &client,
        [&certs](const QSslSocket* socket, bool* accepted, bool* permanently) {
            *accepted = socket->peerCertificate() == certs.front();
            *permanently = false;
        });
    CoreAccount account;
    account.setAccountName("Disposable TLS Core");
    account.setHostName("127.0.0.1");
    account.setPort(config.value("port").toInt());
    account.setUser(fixtureUser);
    account.setPassword(qEnvironmentVariable("QUASSEL_RELAY_PASSWORD"));
    account.setUseKeychain(false);
    account.setStorePassword(false);
    const auto accountId = Client::coreAccountModel()->createOrUpdateAccount(account);
    CoreAccountSettings accountSettings;
    accountSettings.setLastAccount(accountId);
    EXPECT_FALSE(connection->connectToLastCore());
    QSignalSpy connected(&client, &Client::connected);
    QSignalSpy errors(connection, &CoreConnection::connectionError);
    ASSERT_TRUE(connection->connectToCore(accountId));
    ASSERT_TRUE(Client::isConnected() || connected.wait(startupTimeoutMs))
        << (errors.isEmpty() ? "The client did not synchronize." : qPrintable(errors.front().front().toString()));
    ASSERT_EQ(connection->state(), CoreConnection::Synchronized);
    ASSERT_NO_FATAL_FAILURE(verifyRepeatedCoreReconnect(client, accountId));

    const auto* peer = qobject_cast<RemotePeer*>(connection->peer().data());
    ASSERT_NE(peer, nullptr);
    ASSERT_TRUE(peer->isEncrypted());
    const auto* socket = qobject_cast<QSslSocket*>(peer->socket());
    ASSERT_NE(socket, nullptr);
    ASSERT_TRUE(socket->peerCertificate() == certs.front());

    auto* tokens = Client::mcpTokenManager();
    ASSERT_NE(tokens, nullptr);
    QSignalSpy initializedTokens(tokens, &McpTokenManager::initDone);
    ASSERT_TRUE(tokens->isInitialized() || initializedTokens.wait(shutdownTimeoutMs));
    EXPECT_TRUE(tokens->mcpEndpointUrls().isEmpty());
    ASSERT_EQ(tokens->tokens().size(), 1);
    EXPECT_EQ(tokens->tokens().first().name, QStringLiteral("Disposable relay token"));

    QSignalSpy rejected(tokens, &McpTokenManager::tokenCreateFailed);
    tokens->requestCreateTokenWithReply({}, static_cast<uint32_t>(McpTokenScope::Read), 1);
    ASSERT_TRUE(!rejected.isEmpty() || rejected.wait(shutdownTimeoutMs));

    QSignalSpy created(tokens, &McpTokenManager::tokenCreated);
    tokens->requestCreateTokenWithReply("Token from Client", static_cast<uint32_t>(McpTokenScope::Read), 1);
    ASSERT_TRUE(!created.isEmpty() || created.wait(shutdownTimeoutMs));
    ASSERT_EQ(created.size(), 1);
    const auto token = created.first().at(2).toString();
    ASSERT_FALSE(token.isEmpty());
    ASSERT_EQ(tokens->tokens().size(), 2);
    EXPECT_EQ(tokens->tokens().last().name, QStringLiteral("Token from Client"));

    const QUrl endpoint(Client::mcpPassthroughEndpoint());
    ASSERT_EQ(endpoint.host(), QStringLiteral("127.0.0.1"));
    ASSERT_GT(endpoint.port(), 0);

    QNetworkAccessManager http;
    http.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(endpoint);
    request.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setTransferTimeout(shutdownTimeoutMs);
    const auto post = [&](const QByteArray& body) {
        auto* reply = http.post(request, body);
        QSignalSpy finished(reply, &QNetworkReply::finished);
        EXPECT_TRUE(reply->isFinished() || finished.wait(shutdownTimeoutMs));
        EXPECT_EQ(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 200)
            << qPrintable(reply->errorString());
        return reply;
    };

    auto* initialized = post(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-03-26","capabilities":{},"clientInfo":{"name":"relay-test","version":"1"}}})");
    EXPECT_TRUE(QJsonDocument::fromJson(initialized->readAll()).object().value("result").toObject().contains("protocolVersion"));
    const auto session = initialized->rawHeader("Mcp-Session-Id");
    if (!session.isEmpty())
        request.setRawHeader("Mcp-Session-Id", session);

    auto* listed = post(R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"network_list","arguments":{}}})");
    const auto body = QJsonDocument::fromJson(listed->readAll()).object();
    const auto content = body.value("result").toObject().value("content").toArray();
    ASSERT_FALSE(content.isEmpty());
    const auto text = content.first().toObject().value("text").toString().toUtf8();
    const auto networks = QJsonDocument::fromJson(text).object().value("networks").toArray();
    ASSERT_EQ(networks.size(), 1);
    ASSERT_EQ(networks.first().toObject().value("networkName").toString(), fixtureNetwork);

    ASSERT_NO_FATAL_FAILURE(verifyDefaultCodecCompatibility(client));
    ASSERT_NO_FATAL_FAILURE(verifyRemovedCoreIsNotReused(client, accountId));

    QSaveFile completed(fixturePath("client-completed"));
    ASSERT_TRUE(completed.open(QIODevice::WriteOnly));
    ASSERT_TRUE(completed.commit());
}
