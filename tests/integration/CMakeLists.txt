quassel_add_test(SqliteStorageTest LIBRARIES Quassel::Core Quassel::Test::Util)
quassel_add_test(HeadlessSyncTest LIBRARIES Quassel::Client Quassel::Core Quassel::Test::Util)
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
