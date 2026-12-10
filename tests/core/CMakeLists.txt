quassel_add_test(LdapEscapeTest LIBRARIES Quassel::Core)
quassel_add_test(AgentPolicyTest LIBRARIES Quassel::Common Quassel::Core)
quassel_add_test(McpProtocolTest LIBRARIES Quassel::Common Quassel::Core)
quassel_add_test(McpTokenManagerTest LIBRARIES Quassel::Common Quassel::Core)

# These suites exercise core logic. An invalid platform makes accidental GUI startup fail.
set_tests_properties(McpProtocolTest McpTokenManagerTest PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=quassel-test-no-gui"
)
