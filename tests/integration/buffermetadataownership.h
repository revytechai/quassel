// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QUuid>
#include <QPointer>
#include <QScopeGuard>
#include <QTest>

#include "buffersyncer.h"
#include "core.h"
#include "coresession.h"
#include "sessionthread.h"
#include "testglobal.h"

inline void expectBufferMetadataOwnership(UserId owner)
{
    const auto other = Core::addUser("metadata-" + QUuid::createUuid().toString(QUuid::Id128),
                                     QUuid::createUuid().toString(QUuid::Id128));
    ASSERT_TRUE(other.isValid());
    NetworkInfo network;
    network.networkName = "Metadata ownership test";
    ASSERT_TRUE(Core::createNetwork(owner, network));
    const auto buffer = Core::bufferInfo(owner, network.networkId, BufferInfo::ChannelBuffer, "#metadata");
    ASSERT_TRUE(buffer.isValid());

    Message lastSeen(buffer, Message::Plain, "previous", "sender");
    ASSERT_TRUE(Core::storeMessage(lastSeen));
    Message newMessage(buffer, Message::Plain, "next", "sender");
    newMessage.setFlags(Message::Highlight);
    ASSERT_TRUE(Core::storeMessage(newMessage));
    ASSERT_TRUE(lastSeen.msgId().isValid());

    EXPECT_EQ(Core::bufferActivity(owner, buffer.bufferId(), lastSeen.msgId()), Message::Types(Message::Plain));
    EXPECT_EQ(Core::highlightCount(owner, buffer.bufferId(), lastSeen.msgId()), 1);
    EXPECT_EQ(Core::bufferActivity(other, buffer.bufferId(), lastSeen.msgId()), Message::Types());
    EXPECT_EQ(Core::highlightCount(other, buffer.bufferId(), lastSeen.msgId()), 0);

    QPointer<SessionThread> session(Core::instance()->ensureSession(other, false));
    ASSERT_NE(session, nullptr);
    const auto stopSession = qScopeGuard([&] {
        EXPECT_TRUE(Core::instance()->stopSession(other));
        EXPECT_TRUE(QTest::qWaitFor([&] { return session.isNull(); }, 5000));
    });
    ASSERT_TRUE(session->invokeOnSession([&](CoreSession* current) {
        auto* syncer = current->findChild<BufferSyncer*>();
        ASSERT_NE(syncer, nullptr);
        syncer->requestSetLastSeenMsg(buffer.bufferId(), lastSeen.msgId());
        EXPECT_FALSE(syncer->lastSeenMsg(buffer.bufferId()).isValid());
        EXPECT_EQ(syncer->activity(buffer.bufferId()), Message::Types());
        EXPECT_EQ(syncer->highlightCount(buffer.bufferId()), 0);
    }));
}
