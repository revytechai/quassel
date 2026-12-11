quassel_add_module(Client EXPORT)

target_sources(${TARGET} PRIVATE
    abstractmessageprocessor.cpp
    backlogrequester.cpp
    backlogsettings.cpp
    buffermodel.cpp
    buffersettings.cpp
    bufferviewoverlay.cpp
    client.cpp
    clientaliasmanager.cpp
    clientauthhandler.cpp
    clientbacklogmanager.cpp
    clientbufferviewconfig.cpp
    clientbufferviewmanager.cpp
    clientidentity.cpp
    clientignorelistmanager.cpp
    clientirclisthelper.cpp
    clientsettings.cpp
    clienttransfer.cpp
    clienttransfermanager.cpp
    clientuserinputhandler.cpp
    coreaccount.cpp
    coreaccountmodel.cpp
    coreconnection.cpp
    corepasswordresolver.cpp
    execwrapper.cpp
    irclistmodel.cpp
    mcpclientrelay.cpp
    messagefilter.cpp
    messagemodel.cpp
    networkmodel.cpp
    passwordstore.cpp
    selectionmodelsynchronizer.cpp
    transfermodel.cpp
    treemodel.cpp

    # needed for automoc
    abstractui.h
)

target_link_libraries(${TARGET}
    PUBLIC
        ${QUASSEL_QT_CORE_TARGET}
        ${QUASSEL_QT_GUI_TARGET}
        ${QUASSEL_QT_NETWORK_TARGET}
        ${QUASSEL_QT_WIDGETS_TARGET}  # QAbstractItemView in BufferModel
        Quassel::Common
)

if (Qt6Keychain_FOUND)
    target_sources(${TARGET} PRIVATE keychainpasswordstore.cpp)
    target_link_libraries(${TARGET} PRIVATE Qt6Keychain::Qt6Keychain)
    set_property(SOURCE passwordstore.cpp APPEND PROPERTY COMPILE_DEFINITIONS HAVE_KEYCHAIN)

    # QTKEYCHAIN_VERSION is stale in installed headers (0x000100 even in 0.18), so probe for the 0.18 API instead
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_LIBRARIES Qt6Keychain::Qt6Keychain)
    check_cxx_source_compiles("
        #include <qt6keychain/keychain.h>
        int main() {
            QString service;
            QKeychain::ReadPasswordJob job(service);
            job.setMacOSKeychainPreference(QKeychain::MacOSKeychainPreference::LegacyKeychain);
            return 0;
        }" HAVE_QTKEYCHAIN_MACOS_PREF)
    unset(CMAKE_REQUIRED_LIBRARIES)
    if (HAVE_QTKEYCHAIN_MACOS_PREF)
        set_property(SOURCE keychainpasswordstore.cpp APPEND PROPERTY COMPILE_DEFINITIONS HAVE_QTKEYCHAIN_MACOS_PREF)
    endif()
endif()

if (EMBED_DATA)
    set_property(SOURCE client.cpp APPEND PROPERTY COMPILE_DEFINITIONS EMBED_DATA)
endif()

target_link_if_exists(${TARGET} PUBLIC Quassel::Resource::Data)
