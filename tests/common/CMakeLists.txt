quassel_add_test(ExpressionMatchTest)

quassel_add_test(FuncHelpersTest)

quassel_add_test(IrcDecoderTest)

quassel_add_test(IrcEncoderTest)

quassel_add_test(SignalProxyTest
    LIBRARIES
        Quassel::Test::Util
)

quassel_add_test(UiSupportRegexTest
    LIBRARIES
        Quassel::UiSupport
)

quassel_add_test(UiStyleTest
    LIBRARIES
        Quassel::QtUi
        Quassel::UiSupport
        Quassel::Test::Util
)

quassel_add_test(CoreAccountTest
    LIBRARIES
        Quassel::Client
        Quassel::Test::Util
)

quassel_add_test(PasswordStoreTest
    LIBRARIES
        Quassel::Client
        Quassel::Test::Util
)

quassel_add_test(ToolBarActionProviderTest
    LIBRARIES
        Quassel::UiSupport
        Quassel::Client
        Quassel::Test::Util
)

quassel_add_test(TypesTest)

quassel_add_test(UtilTest)

quassel_add_test(BufferModelTest
    LIBRARIES
        Quassel::Client
        Quassel::Test::Util
)

quassel_add_test(TabCompleterTest
    LIBRARIES
        Quassel::UiSupport
        Quassel::Client
        Quassel::Test::Util
)
