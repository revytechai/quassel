// SPDX-License-Identifier: GPL-2.0-or-later

#include "testglobal.h"

#include <memory>
#include <vector>

#include <QCoreApplication>
#include <QDataStream>
#include <QIODevice>
#include <QNetworkProxy>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <QtEndian>

#include "authhandler.h"
#include "core.h"
#include "integrationtestsupport.h"
#include "peerfactory.h"
#include "protocol.h"
#include "remotepeer.h"
#include "serializers/serializers.h"

namespace {

constexpr int waitMs = 5000;

QByteArray negotiation(quint32 features = 0)
{
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out << (Protocol::magic | features) << (quint32{0x80000000} | Protocol::DataStreamProtocol);
    return bytes;
}

QByteArray registration()
{
    QByteArray payload;
    QDataStream out(&payload, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_4_2);
    out << QVariantList{QByteArray("MsgType"), QStringLiteral("ClientInit")};

    QByteArray frame;
    QDataStream size(&frame, QIODevice::WriteOnly);
    size << quint32(payload.size());
    frame.append(payload);
    return frame;
}

QString replyType(const QByteArray& payload)
{
    QDataStream in(payload);
    in.setVersion(QDataStream::Qt_4_2);
    QVariantList reply;
    if (!Serializers::deserialize(in, {}, reply))
        return {};
    for (qsizetype i = 0; i + 1 < reply.size(); i += 2) {
        if (reply.at(i).toByteArray() == "MsgType")
            return reply.at(i + 1).toString();
    }
    return {};
}

QString readReply(QTcpSocket& socket)
{
    if (!QTest::qWaitFor([&] { return socket.bytesAvailable() >= 4; }, waitMs))
        return {};
    const auto prefix = socket.peek(4);
    const auto size = qFromBigEndian<quint32>(prefix.constData());
    if (!QTest::qWaitFor([&] { return socket.bytesAvailable() >= 4 + qint64(size); }, waitMs))
        return {};
    socket.read(4);
    return replyType(socket.read(size));
}

class RegistrationObserver : public AuthHandler
{
public:
    using AuthHandler::handle;

    void handle(const Protocol::ClientRegistered&) override { registered = true; }
    void handle(const Protocol::LoginSuccess&) override { loggedIn = true; }
    void handle(const Protocol::SessionState&) override {}

    bool registered = false;
    bool loggedIn = false;
};

}  // namespace

TEST(NativeHandshakeTest, enforcesTransportAndAdmissionPolicies)
{
    const auto openssl = QStandardPaths::findExecutable("openssl");
    if (openssl.isEmpty() || !QSslSocket::supportsSsl())
        GTEST_SKIP() << "The native handshake test requires the OpenSSL command and Qt TLS support.";

    QTemporaryDir fixture;
    ASSERT_TRUE(fixture.isValid());
    const auto cert = fixture.filePath("fixture.crt");
    const auto key = fixture.filePath("fixture-private");
    QProcess generate;
    generate.start(openssl, {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=localhost",
                             "-keyout", key, "-out", cert});
    ASSERT_TRUE(generate.waitForFinished(waitMs));
    ASSERT_EQ(generate.exitCode(), 0) << generate.readAllStandardError().constData();

    auto env = QProcessEnvironment::systemEnvironment();
    for (const auto* setting : {"GTEST_TOTAL_SHARDS", "GTEST_SHARD_INDEX", "GTEST_SHARD_STATUS_FILE", "GTEST_REPEAT"})
        env.remove(setting);
    env.insert("QUASSEL_NATIVE_HANDSHAKE_WORKER", "1");
    for (const auto* flag : {"--require-tls", "--require-ssl"}) {
        SCOPED_TRACE(flag);
        QTemporaryDir config(fixture.filePath("core-XXXXXX"));
        ASSERT_TRUE(config.isValid());
        QProcess worker;
        worker.setProcessEnvironment(env);
        worker.setProcessChannelMode(QProcess::MergedChannels);
        worker.start(QCoreApplication::applicationFilePath(),
                     {"--gtest_filter=NativeHandshakeWorker.localCore", "--configdir", config.path(), "--listen", "127.0.0.1",
                      "--port", "0", "--tls-cert", cert, "--tls-key", key, flag});
        if (!worker.waitForFinished(30'000)) {
            worker.kill();
            worker.waitForFinished(waitMs);
            FAIL() << worker.readAll().constData();
        }
        const auto output = worker.readAll();
        ASSERT_EQ(worker.exitStatus(), QProcess::NormalExit) << output.constData();
        ASSERT_EQ(worker.exitCode(), 0) << output.constData();
        EXPECT_TRUE(output.contains("[       OK ] NativeHandshakeWorker.localCore")) << output.constData();
    }
}

TEST(NativeHandshakeWorker, localCore)
{
    if (!qEnvironmentVariableIsSet("QUASSEL_NATIVE_HANDSHAKE_WORKER"))
        GTEST_SKIP();

    test::QuasselTestSupport::ensureInitialized(Quassel::CoreOnly);
    ASSERT_TRUE(Quassel::isOptionSet("require-tls"));
    ASSERT_TRUE(Quassel::isOptionSet("require-ssl"));
    Core core;
    core.init();
    const QString user = "native-handshake-test";
    const auto password = QUuid::createUuid().toString(QUuid::Id128);
    ASSERT_TRUE(Core::setup(user, password, "SQLite", {}, "Database", {}).isEmpty());

    quint16 port = 0;
    for (const auto* listener : core.findChildren<QTcpServer*>()) {
        if (listener->isListening() && listener->serverAddress() == QHostAddress::LocalHost)
            port = listener->serverPort();
    }
    ASSERT_NE(port, 0);
    const auto handlers = [&] {
        QList<QObject*> result;
        for (auto* child : core.children()) {
            if (child->inherits("CoreAuthHandler"))
                result.append(child);
        }
        return result;
    };
    const auto pendingBytes = [&] {
        const auto pending = handlers();
        if (pending.size() != 1)
            return qint64{-1};
        auto* socket = pending.front()->findChild<QSslSocket*>();
        return socket ? socket->bytesAvailable() : -1;
    };
    const auto connectToCore = [&](QTcpSocket& client) {
        client.setProxy(QNetworkProxy::NoProxy);
        client.connectToHost(QHostAddress::LocalHost, port);
        return client.waitForConnected(waitMs);
    };
    const QByteArray forwardedAddress = "PROXY TCP4 192.0.2.10 127.0.0.1 4321 4242\r\n";

    {
        SCOPED_TRACE("A fragmented valid PROXY header preserves the local exception");
        QTcpSocket client;
        ASSERT_TRUE(connectToCore(client));
        client.write("PR");
        ASSERT_TRUE(QTest::qWaitFor([&] { return pendingBytes() == 2; }, waitMs));
        client.write("OXY UNKNOWN\r\n" + negotiation() + registration());
        ASSERT_TRUE(QTest::qWaitFor([&] { return client.bytesAvailable() >= 4; }, waitMs));
        client.read(4);
        EXPECT_EQ(readReply(client), "ClientInitAck");
    }
    {
        SCOPED_TRACE("A trusted proxy reports a non-loopback client");
        QTcpSocket client;
        ASSERT_TRUE(connectToCore(client));
        client.write(forwardedAddress + negotiation() + registration());
        ASSERT_TRUE(QTest::qWaitFor([&] { return client.bytesAvailable() >= 4; }, waitMs));
        client.read(4);
        EXPECT_EQ(readReply(client), "ClientInitReject");
        EXPECT_TRUE(QTest::qWaitFor([&] { return client.state() == QAbstractSocket::UnconnectedState; }, waitMs));
    }
    for (const auto proto : {Protocol::DataStreamProtocol, Protocol::LegacyProtocol}) {
        SCOPED_TRACE(static_cast<int>(proto));
        auto client = std::make_unique<QSslSocket>();
        auto* socket = client.get();
        const auto certificates = QSslCertificate::fromPath(Quassel::optionValue("tls-cert"));
        ASSERT_EQ(certificates.size(), 1);
        auto config = socket->sslConfiguration();
        config.setCaCertificates(certificates);
        socket->setSslConfiguration(config);
        socket->setPeerVerifyName("localhost");
        ASSERT_TRUE(connectToCore(*socket));
        socket->write(forwardedAddress);

        RegistrationObserver observer;
        const PeerFactory::ProtoDescriptor protocol(proto, 0);
        if (proto == Protocol::DataStreamProtocol) {
            socket->write(negotiation(Protocol::Encryption));
            ASSERT_TRUE(QTest::qWaitFor([&] { return socket->bytesAvailable() >= 4; }, waitMs));
            socket->read(4);
            socket->startClientEncryption();
            ASSERT_TRUE(QTest::qWaitFor([&] { return socket->isEncrypted(); }, waitMs));
        }

        std::unique_ptr<RemotePeer> peer(PeerFactory::createPeer(protocol, &observer, socket, Compressor::NoCompression));
        ASSERT_NE(peer, nullptr);
        client.release();  // RemotePeer owns the socket.
        peer->dispatch(Protocol::RegisterClient({}, "TLS test", {}, true));
        ASSERT_TRUE(QTest::qWaitFor([&] { return observer.registered; }, waitMs));
        if (proto == Protocol::LegacyProtocol) {
            socket->startClientEncryption();
            ASSERT_TRUE(QTest::qWaitFor([&] { return socket->isEncrypted(); }, waitMs));
        }
        peer->dispatch(Protocol::Login(user, password));
        EXPECT_TRUE(QTest::qWaitFor([&] { return observer.loggedIn; }, waitMs));
    }
    {
        SCOPED_TRACE("A compressed registration can span multiple decompression chunks");
        auto client = std::make_unique<QTcpSocket>();
        ASSERT_TRUE(connectToCore(*client));
        client->write(negotiation(Protocol::Compression));
        ASSERT_TRUE(QTest::qWaitFor([&] { return client->bytesAvailable() >= 4; }, waitMs));
        const auto reply = client->read(4);
        ASSERT_TRUE(qFromBigEndian<quint32>(reply.constData()) >> 24 & Protocol::Compression);
        RegistrationObserver observer;
        const PeerFactory::ProtoDescriptor protocol(Protocol::DataStreamProtocol, 0);
        std::unique_ptr<RemotePeer> peer(PeerFactory::createPeer(protocol, &observer, client.get(), Compressor::BestCompression));
        ASSERT_NE(peer, nullptr);
        client.release();  // RemotePeer owns the socket.
        peer->dispatch(Protocol::RegisterClient({}, QString(48 * 1024, QLatin1Char('x')), {}));
        EXPECT_TRUE(QTest::qWaitFor([&] { return observer.registered; }, waitMs));
    }
    ASSERT_TRUE(QTest::qWaitFor([&] { return handlers().isEmpty(); }, waitMs));
    {
        SCOPED_TRACE("A backlogged handshake stops accepting requests");
        QTcpSocket client;
        ASSERT_TRUE(connectToCore(client));
        client.write(negotiation());
        ASSERT_TRUE(QTest::qWaitFor([&] { return client.bytesAvailable() >= 4; }, waitMs));
        const auto pending = handlers();
        ASSERT_EQ(pending.size(), 1);
        auto* auth = qobject_cast<AuthHandler*>(pending.front());
        ASSERT_NE(auth, nullptr);
        auto* socket = auth->socket();
        const QByteArray queuedReply(512 * 1024, ' ');
        ASSERT_EQ(socket->write(queuedReply), queuedReply.size());
        ASSERT_GE(socket->bytesToWrite(), queuedReply.size());
        auth->handle(Protocol::RegisterClient({}, {}, {}));
        EXPECT_TRUE(QTest::qWaitFor([&] { return client.state() == QAbstractSocket::UnconnectedState && handlers().isEmpty(); }, waitMs));
    }
    {
        SCOPED_TRACE("An incomplete PROXY line is refused at the v1 byte bound");
        QTcpSocket client;
        ASSERT_TRUE(connectToCore(client));
        client.write("PROXY " + QByteArray(100, 'x'));
        ASSERT_TRUE(QTest::qWaitFor([&] { return pendingBytes() == 106; }, waitMs));
        client.write("x");
        EXPECT_TRUE(QTest::qWaitFor([&] { return client.state() == QAbstractSocket::UnconnectedState && handlers().isEmpty(); }, waitMs));
    }
    {
        SCOPED_TRACE("Idle handshakes are capped and reclaimed at their deadline");
        std::vector<std::unique_ptr<QTcpSocket>> clients;
        for (int i = 0; i < 8; ++i) {
            clients.push_back(std::make_unique<QTcpSocket>());
            ASSERT_TRUE(connectToCore(*clients.back()));
        }
        ASSERT_TRUE(QTest::qWaitFor([&] { return handlers().size() == 8; }, waitMs));
        QTcpSocket excess;
        excess.connectToHost(QHostAddress::LocalHost, port);
        EXPECT_TRUE(excess.waitForConnected(waitMs));
        EXPECT_TRUE(QTest::qWaitFor([&] { return excess.state() == QAbstractSocket::UnconnectedState; }, waitMs));
        ASSERT_EQ(handlers().size(), 8);

        auto* first = handlers().front();
        QPointer<QSslSocket> expiredSocket = first->findChild<QSslSocket*>();
        ASSERT_FALSE(expiredSocket.isNull());
        EXPECT_GT(expiredSocket->readBufferSize(), 0);
        auto* deadline = first->findChild<QTimer*>();
        ASSERT_NE(deadline, nullptr);
        ASSERT_TRUE(deadline->isActive());
        EXPECT_TRUE(deadline->isSingleShot());
        deadline->start(1);
        ASSERT_TRUE(QTest::qWaitFor([&] { return expiredSocket.isNull() && handlers().size() == 7; }, waitMs));
        QTcpSocket replacement;
        ASSERT_TRUE(connectToCore(replacement));
        EXPECT_TRUE(QTest::qWaitFor([&] { return handlers().size() == 8; }, waitMs));
    }
}
