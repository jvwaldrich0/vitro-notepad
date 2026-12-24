# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
project(vitro-notepad VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(APP_ID io.github.jvwaldrich0.VitroNotepad)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.9 REQUIRED COMPONENTS Quick Svg DBus Widgets LinguistTools)
find_package(Qt6 OPTIONAL_COMPONENTS Test)
find_package(KF6WindowSystem REQUIRED)
find_package(KF6SyntaxHighlighting REQUIRED)
include(GNUInstallDirs)
qt_standard_project_setup(REQUIRES 6.9 I18N_TRANSLATED_LANGUAGES pt es)

file(GLOB QML_FILES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS qml/*.qml)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set(CORE src/text.h src/text.cpp src/codec.h src/codec.cpp src/disk.h src/disk.cpp src/vault.h src/vault.cpp src/search.h src/search.cpp
    src/document.h src/document.cpp src/notepad.h src/notepad.cpp src/colors.h src/colors.cpp src/editor.h src/editor.cpp src/access.h src/access.cpp)
set(LIBS Qt6::Quick Qt6::Svg Qt6::DBus KF6::WindowSystem KF6::SyntaxHighlighting)

qt_add_executable(vitro-notepad src/main.cpp)
qt_add_qml_module(vitro-notepad URI VitroNotepad
    SOURCES ${CORE} src/frame.h src/frame.cpp src/mark.h src/mark.cpp
    QML_FILES ${QML_FILES})
target_include_directories(vitro-notepad PRIVATE src)
target_compile_definitions(vitro-notepad PRIVATE APP_ID="${APP_ID}" APP_VERSION="${PROJECT_VERSION}")
target_compile_options(vitro-notepad PRIVATE -Wall -Wextra)
target_link_libraries(vitro-notepad PRIVATE ${LIBS} Qt6::Widgets)
qt_add_resources(vitro-notepad "icon" PREFIX "/" BASE data FILES data/icon.svg)
qt_add_translations(TARGETS vitro-notepad TS_FILES i18n/vitro-notepad_pt.ts i18n/vitro-notepad_es.ts RESOURCE_PREFIX /i18n)

if(TARGET Qt6::Test)
    enable_testing()
    qt_add_executable(tst_notepad EXCLUDE_FROM_ALL tests/tst_notepad.cpp ${CORE})
    target_include_directories(tst_notepad PRIVATE src)
    target_compile_options(tst_notepad PRIVATE -Wall -Wextra)
    target_link_libraries(tst_notepad PRIVATE ${LIBS} Qt6::Test)
    add_test(NAME notepad COMMAND tst_notepad)
    set_tests_properties(notepad PROPERTIES TIMEOUT 180 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

configure_file(data/vitro-notepad.desktop.in ${APP_ID}.desktop @ONLY)
install(TARGETS vitro-notepad)
install(FILES ${CMAKE_BINARY_DIR}/${APP_ID}.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME ${APP_ID}.svg)
