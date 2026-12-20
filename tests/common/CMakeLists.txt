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

quassel_add_test(IconFallbackTest LIBRARIES Quassel::UiSupport)

# Stage the checkout's styles and bundled fallback theme for build-tree tests.
add_custom_target(UiStyleTestData
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/data/stylesheets"
        "$<TARGET_FILE_DIR:UiStyleTest>/data/stylesheets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/3rdparty/icons/breeze-dark"
        "${CMAKE_SOURCE_DIR}/icons/breeze-dark"
        "$<TARGET_FILE_DIR:UiStyleTest>/data/icons/breeze-dark"
    VERBATIM
)
add_dependencies(UiStyleTest UiStyleTestData)
add_dependencies(IconFallbackTest UiStyleTestData)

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

quassel_add_test(SerializersTest)

quassel_add_test(UtilTest)

quassel_add_test(BufferModelTest
    LIBRARIES
        Quassel::Client
        Quassel::Test::Util
)

quassel_add_test(FavouriteChannelsTest LIBRARIES Quassel::QtUi Quassel::Test::Util)
quassel_add_test(NetworkSettingsTest LIBRARIES Quassel::QtUi Quassel::Test::Util)
quassel_add_test(PresetNetworksTest LIBRARIES Quassel::Test::Util)
add_custom_target(PresetNetworksTestData
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:PresetNetworksTest>/data"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/data/networks.ini" "$<TARGET_FILE_DIR:PresetNetworksTest>/data/networks.ini"
    VERBATIM
)
add_dependencies(PresetNetworksTest PresetNetworksTestData)

quassel_add_test(TabCompleterTest
    LIBRARIES
        Quassel::UiSupport
        Quassel::Client
        Quassel::Test::Util
)
