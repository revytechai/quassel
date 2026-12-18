quassel_add_test(SqliteStorageTest LIBRARIES Quassel::Core Quassel::Test::Util)
quassel_add_test(SqliteSchemaTest LIBRARIES Quassel::Core Quassel::Test::Util)
quassel_add_test(HeadlessSyncTest LIBRARIES Quassel::Client Quassel::Core Quassel::Test::Util)
quassel_add_test(NativeHandshakeTest LIBRARIES Quassel::Core Quassel::Test::Util)
set_tests_properties(NativeHandshakeTest PROPERTIES
    SKIP_REGULAR_EXPRESSION "The native handshake test requires"
)
quassel_add_test(ChannelSyncTest LIBRARIES Quassel::Client Quassel::UiSupport Quassel::Core Quassel::Test::Util)
quassel_add_test(MonolithicLifecycleTest LIBRARIES Quassel::Client Quassel::Core Quassel::Test::Util)
quassel_add_test(PostgreSqlStorageTest LIBRARIES Quassel::Core Quassel::Test::Util)
quassel_add_test(StandaloneBufferWindowTest LIBRARIES Quassel::QtUi Quassel::UiSupport Quassel::Client Quassel::Core Quassel::Test::Util)
quassel_add_test(McpLiveTransportTest LIBRARIES Quassel::QtUi Quassel::UiSupport Quassel::Client Quassel::Core Quassel::Test::Util)
target_include_directories(McpLiveTransportTest PRIVATE
    ${CMAKE_BINARY_DIR}/src/qtui
    ${CMAKE_BINARY_DIR}/src/qtui/quassel_qtui_autogen/include
    ${CMAKE_SOURCE_DIR}/src/qtui/settingspages
)

quassel_add_test(McpRelayTlsTest LIBRARIES Quassel::Client Quassel::Core Quassel::Test::Util)
set_tests_properties(McpRelayTlsTest PROPERTIES
    ENVIRONMENT "GTEST_FILTER=McpRelayTlsTest.forwardsMcpOverAuthenticatedCoreConnection"
    SKIP_REGULAR_EXPRESSION "The TLS relay test requires"
)
add_test(NAME McpDirectStartupTest
    COMMAND McpRelayTlsTest --gtest_filter=McpRelayTlsTest.startsDirectMcpWithoutAnIrcClientListener)
