// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace McpRelayLimits {
constexpr int maxHeaderBytes = 16 * 1024;
constexpr int maxBodyBytes = 1024 * 1024;
constexpr int maxRequestBytes = maxHeaderBytes + 4 + maxBodyBytes;
constexpr int maxReplyBytes = 4 * 1024 * 1024;
constexpr int timeoutMs = 15000;
constexpr int maxQueuedRequests = 32;
constexpr int maxCoreQueuedOutput = 2 * maxReplyBytes;
constexpr int maxClientQueuedOutput = 2 * maxRequestBytes + 64 * 1024;
// Allow for the Quassel frame, compression overhead, and TLS record headers.
constexpr int frameAllowance = 64 * 1024;

constexpr bool canQueueReply(long long queuedBytes, long long replyBytes)
{
    return replyBytes <= maxReplyBytes && queuedBytes <= maxCoreQueuedOutput - replyBytes - frameAllowance;
}
constexpr bool canQueueRequest(long long queuedBytes, long long requestBytes)
{
    return requestBytes <= maxRequestBytes && queuedBytes <= maxClientQueuedOutput - requestBytes - frameAllowance;
}
} // namespace McpRelayLimits
