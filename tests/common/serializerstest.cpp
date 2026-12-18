// SPDX-License-Identifier: GPL-2.0-or-later

#include "testglobal.h"

#include <QByteArray>
#include <QDataStream>
#include <QIODevice>
#include <QVariant>

#include "serializers/serializers.h"

namespace {

QVariant nestedValue(int depth)
{
    QVariant value = 42;
    for (int level = 1; level < depth; ++level) {
        if (level % 2)
            value = QVariantList{value};
        else
            value = QVariantMap{{"child", value}};
    }
    return value;
}

}  // namespace

TEST(SerializersTest, limitsVariantNestingAndResetsTheBudget)
{
    const auto supported = nestedValue(64);
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_4_2);
    out << nestedValue(65);
    ASSERT_EQ(out.status(), QDataStream::Ok);
    QByteArray supportedBytes;
    QDataStream supportedOut(&supportedBytes, QIODevice::WriteOnly);
    supportedOut.setVersion(QDataStream::Qt_4_2);
    supportedOut << supported;

    QDataStream first(bytes);
    first.setVersion(QDataStream::Qt_4_2);
    QVariant decoded;
    EXPECT_FALSE(Serializers::deserialize(first, {}, decoded));
    EXPECT_EQ(first.status(), QDataStream::ReadCorruptData);

    QDataStream second(supportedBytes);
    second.setVersion(QDataStream::Qt_4_2);
    ASSERT_TRUE(Serializers::deserialize(second, {}, decoded));
    EXPECT_TRUE(second.atEnd());
    EXPECT_EQ(decoded, supported);
}

TEST(SerializersTest, allowsIndependentBranchesAtTheDepthLimit)
{
    const QVariantList input{nestedValue(64), nestedValue(64)};
    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_4_2);
    out << input;

    QDataStream in(bytes);
    in.setVersion(QDataStream::Qt_4_2);
    QVariantList decoded;
    ASSERT_TRUE(Serializers::deserialize(in, {}, decoded));
    EXPECT_TRUE(in.atEnd());
    EXPECT_EQ(decoded, input);
}
