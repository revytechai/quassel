add_subdirectory(common)

find_package(Git QUIET)
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Git_FOUND AND Python3_Interpreter_FOUND)
    add_test(NAME SourceArchiveTest
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/integration/source-archive-test.py")
endif()

if (BUILD_CORE)
    add_subdirectory(core)
    add_subdirectory(integration)
endif()
