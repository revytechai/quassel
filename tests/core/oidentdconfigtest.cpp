// SPDX-License-Identifier: GPL-2.0-or-later

#include "testglobal.h"

#include "oidentdconfiggenerator.h"

TEST(OidentdConfigTest, preservesPrintableRepliesUsingConfigurationEscapes)
{
    EXPECT_EQ(OidentdConfigGenerator::formatReply(4242, "user-name_1"),
              "lport 4242 { reply \"user-name_1\" } # stanza created by Quassel\n");
    EXPECT_EQ(OidentdConfigGenerator::formatReply(4242, QStringLiteral(R"(quoted"part\literal#%3)")),
              "lport 4242 { reply \"quoted\\\"part\\\\literal#%3\" } # stanza created by Quassel\n");
    EXPECT_TRUE(OidentdConfigGenerator::formatReply(4242, QStringLiteral("café")).contains(QByteArray("caf\xe9")));
}

TEST(OidentdConfigTest, refusesControlBytesAndLossyEncoding)
{
    EXPECT_TRUE(OidentdConfigGenerator::formatReply(4242, {}).isEmpty());
    EXPECT_TRUE(OidentdConfigGenerator::formatReply(4242, QStringLiteral("line\nbreak")).isEmpty());
    EXPECT_TRUE(OidentdConfigGenerator::formatReply(4242, QStringLiteral("carriage\rreturn")).isEmpty());
    EXPECT_TRUE(OidentdConfigGenerator::formatReply(4242, QStringLiteral("null") + QChar::Null).isEmpty());
    EXPECT_TRUE(OidentdConfigGenerator::formatReply(4242, QStringLiteral("東京")).isEmpty());
}
