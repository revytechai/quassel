if (BUILD_GUI)
    if (WITH_KF)
        set(DESKTOP_FILE "quasselclient")

        if (WANT_MONO)
            set(DESKTOP_FILE "quassel")
        endif()

        configure_file(quassel.notifyrc.in quassel.notifyrc @ONLY)

        install(FILES ${CMAKE_BINARY_DIR}/data/quassel.notifyrc DESTINATION ${CMAKE_INSTALL_KNOTIFYRCDIR})
    endif()

    if (UNIX AND NOT APPLE)
        if (WANT_QTCLIENT)
            install(FILES quasselclient.desktop DESTINATION ${CMAKE_INSTALL_APPDIR})
        endif()

        if (WANT_MONO)
            install(FILES quassel.desktop DESTINATION ${CMAKE_INSTALL_APPDIR})
        endif()
    endif()

    quassel_add_resource(Data PREFIX data PATTERNS
        networks.ini
        stylesheets/*.qss
    )

    if (NOT EMBED_DATA)
        install(FILES networks.ini DESTINATION ${CMAKE_INSTALL_DATADIR}/quassel)
        install(DIRECTORY stylesheets DESTINATION ${CMAKE_INSTALL_DATADIR}/quassel)
    endif()

    if (NOT WIN32)
        install(DIRECTORY scripts DESTINATION ${CMAKE_INSTALL_DATADIR}/quassel USE_SOURCE_PERMISSIONS)
    endif()
endif()

if (BUILD_CORE AND CMAKE_INSTALL_MANDIR AND NOT BUNDLE)
    install(FILES quasselcore-mcp.7 DESTINATION "${CMAKE_INSTALL_MANDIR}/man7")
endif()
