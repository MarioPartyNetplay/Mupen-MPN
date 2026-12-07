#
# Mupen MPN CMakeLists.txt
#
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if (APPLE)
    find_program(BREW_EXECUTABLE brew)
    if(BREW_EXECUTABLE)
        execute_process(
            COMMAND ${BREW_EXECUTABLE} --prefix molten-vk
            OUTPUT_VARIABLE MOLTEN_VK_PREFIX
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(MOLTEN_VK_PREFIX AND EXISTS "${MOLTEN_VK_PREFIX}/include/vulkan/vulkan.h")
            set(Vulkan_INCLUDE_DIR "${MOLTEN_VK_PREFIX}/include" CACHE PATH "MoltenVK headers" FORCE)
        endif()
    endif()
    if(NOT Vulkan_INCLUDE_DIR)
        foreach(_prefix
            "/opt/local"
            "/usr/local/opt/molten-vk"
            "/opt/homebrew/opt/molten-vk"
            "/usr/local/opt/vulkan-headers"
            "/opt/homebrew/opt/vulkan-headers")
            if(EXISTS "${_prefix}/include/vulkan/vulkan.h")
                set(Vulkan_INCLUDE_DIR "${_prefix}/include" CACHE PATH "Vulkan headers" FORCE)
                break()
            endif()
        endforeach()
    endif()
endif()

find_package(Vulkan QUIET)
if (Vulkan_INCLUDE_DIRS AND NOT Vulkan_INCLUDE_DIR)
    set(Vulkan_INCLUDE_DIR "${Vulkan_INCLUDE_DIRS}")
endif()

find_package(Qt6 COMPONENTS Gui Widgets Core Network REQUIRED)

if (NOT WIN32 AND UNIX AND NOT APPLE)
    find_package(Qt6 REQUIRED COMPONENTS DBus)
endif()

if (APPLE)
    set(CMAKE_MACOSX_RPATH ON)
endif()

if (PORTABLE_INSTALL)
    add_definitions(-DPORTABLE_INSTALL)
endif(PORTABLE_INSTALL)

if (UPDATER)
    find_package(Qt6 COMPONENTS Network REQUIRED)
    add_definitions(-DUPDATER)
endif(UPDATER)

if (APPIMAGE_UPDATER)
    add_definitions(-DAPPIMAGE_UPDATER)
endif(APPIMAGE_UPDATER)

if (KCA_DRAG_DROP)
    find_package(KF6CoreAddons REQUIRED)
    add_definitions(-DKCA_DRAG_DROP)
endif(KCA_DRAG_DROP)

if (NETPLAY)
    find_package(Qt6 COMPONENTS Network REQUIRED)
    add_definitions(-DNETPLAY -DWEBRTC_P2P)

    find_package(libdatachannel CONFIG QUIET)
    if (NOT libdatachannel_FOUND)
        if (LIBDATACHANNEL_EXTERNAL_TARGET)
        endif()
    endif()
endif(NETPLAY)

find_package(SDL3 REQUIRED)

set(RMG_SOURCES
    UserInterface/MainWindow.cpp
    UserInterface/MainWindow.ui
    UserInterface/Widget/RomBrowser/RomBrowserWidget.cpp
    UserInterface/Widget/RomBrowser/RomBrowserListViewWidget.cpp
    UserInterface/Widget/RomBrowser/RomBrowserGridViewWidget.cpp
    UserInterface/Widget/RomBrowser/RomBrowserLoadingWidget.cpp
    UserInterface/Widget/RomBrowser/RomBrowserEmptyWidget.cpp
    UserInterface/Widget/RomBrowser/RomBrowserEmptyWidget.ui
    UserInterface/Widget/RomBrowser/RomBrowserSearchWidget.cpp
    UserInterface/Widget/Render/DummyWidget.cpp
    UserInterface/Widget/Render/OGLWidget.cpp
    UserInterface/Widget/Render/VKWidget.cpp
    UserInterface/Widget/KeybindButton.cpp
    UserInterface/Dialog/SettingsDialog.cpp
    UserInterface/Dialog/SettingsDialog.ui
    UserInterface/Dialog/InputPluginDialog.cpp
    UserInterface/Dialog/Cheats/CheatsCommon.cpp
    UserInterface/Dialog/Cheats/CheatsDialog.cpp
    UserInterface/Dialog/Cheats/CheatsDialog.ui
    UserInterface/Dialog/Cheats/AddCheatDialog.cpp
    UserInterface/Dialog/Cheats/AddCheatDialog.ui
    UserInterface/Dialog/Cheats/ChooseCheatOptionDialog.cpp
    UserInterface/Dialog/Cheats/ChooseCheatOptionDialog.ui
    UserInterface/Dialog/Modifications/ModificationsDialog.cpp
    UserInterface/Dialog/Modifications/ModificationsDialog.ui
    UserInterface/Dialog/BoardDownloader/BoardDownloaderCommon.cpp
    UserInterface/Dialog/BoardDownloader/BoardProjectCardWidget.cpp
    UserInterface/Dialog/BoardDownloader/BoardDownloaderDialog.cpp
    UserInterface/Dialog/BoardDownloader/BoardDownloaderDialog.ui
    UserInterface/Dialog/BoardDownloader/BoardDownloaderDetailDialog.cpp
    UserInterface/Dialog/BoardDownloader/BoardDownloaderDetailDialog.ui
    UserInterface/Dialog/RomInfoDialog.cpp
    UserInterface/Dialog/RomInfoDialog.ui
    UserInterface/Dialog/AboutDialog.cpp
    UserInterface/Dialog/AboutDialog.ui
    UserInterface/Dialog/LogDialog.cpp
    UserInterface/Dialog/LogDialog.ui
    UserInterface/NoFocusDelegate.cpp
    UserInterface/EventFilter.cpp
    UserInterface/UIResources.rc
    UserInterface/UIResources.qrc
    Thread/RomSearcherThread.cpp
    Thread/EmulationThread.cpp
    Utilities/QtKeyToSdl3Key.cpp
    Utilities/QtMessageBox.cpp
    OnScreenDisplay.cpp
    Callbacks.cpp
    VidExt.cpp
    main.cpp
)

if (APPLE)
    list(APPEND RMG_SOURCES
        AngleContext.mm
    )
endif()

if (UPDATER)
    list(APPEND RMG_SOURCES
        UserInterface/Dialog/Update/UpdateDialog.cpp
        UserInterface/Dialog/Update/UpdateDialog.ui
        UserInterface/Dialog/Update/DownloadUpdateDialog.cpp
        UserInterface/Dialog/Update/DownloadUpdateDialog.ui
        UserInterface/Dialog/Update/InstallUpdateDialog.cpp
        UserInterface/Dialog/Update/InstallUpdateDialog.ui
    )
endif(UPDATER)

if (NETPLAY)
    list(APPEND RMG_SOURCES
        UserInterface/Dialog/Netplay/NetplayCommon.cpp
        UserInterface/Dialog/Netplay/NetplayLobbyDialog.cpp
        UserInterface/Dialog/Netplay/NetplayLobbyDialog.ui
        UserInterface/Dialog/Netplay/CreateNetplaySessionDialog.cpp
        UserInterface/Dialog/Netplay/CreateNetplaySessionDialog.ui
        UserInterface/Dialog/Netplay/NetplaySessionBrowserDialog.cpp
        UserInterface/Dialog/Netplay/NetplaySessionBrowserDialog.ui
        UserInterface/Dialog/Netplay/NetplaySessionDialog.cpp
        UserInterface/Dialog/Netplay/NetplaySessionDialog.ui
        UserInterface/Dialog/Netplay/NetplaySessionPasswordDialog.cpp
        UserInterface/Dialog/Netplay/NetplaySessionPasswordDialog.ui
        UserInterface/Widget/Netplay/NetplaySessionBrowserWidget.cpp
        UserInterface/Widget/Netplay/NetplaySessionBrowserLoadingWidget.cpp
        UserInterface/Widget/Netplay/NetplaySessionBrowserEmptyWidget.cpp
        UserInterface/Widget/Netplay/NetplaySessionBrowserEmptyWidget.ui
        UserInterface/Widget/Netplay/CreateNetplaySessionWidget.cpp
        UserInterface/Widget/Netplay/CreateNetplaySessionEmptyWidget.cpp
        UserInterface/Widget/Netplay/CreateNetplaySessionEmptyWidget.ui
        Netplay/SocketIO/SocketIOClient.cpp
        Netplay/SocketIO/SocketIOServer.cpp
        Netplay/NetplayEnet.cpp
        Netplay/WebRTC/WebRTCPeer.cpp
        Netplay/WebRTC/TurnCredentialClient.cpp
        Netplay/NetplayUpnp.cpp
        Netplay/NetplayHostRegistry.cpp
        Netplay/NetplayIndexClient.cpp
        Netplay/AnalyticsClient.cpp
        Netplay/Juice/JuiceTraversal.cpp
        Netplay/NetplayCoordinator.cpp
        Netplay.cpp
    )
endif(NETPLAY)

set_source_files_properties(${IMGUI_SOURCES} PROPERTIES GENERATED TRUE)
list(APPEND RMG_SOURCES ${IMGUI_SOURCES})

if (APPLE AND PORTABLE_INSTALL)
    add_executable(RMG MACOSX_BUNDLE ${RMG_SOURCES})
elseif (CMAKE_BUILD_TYPE MATCHES Release)
    add_executable(RMG WIN32 ${RMG_SOURCES})
else()
    add_executable(RMG ${RMG_SOURCES})
endif()

set_target_properties(RMG PROPERTIES
    OUTPUT_NAME "Mupen-MPN"
)

# Ingest token is supplied by CI (GitHub Actions secret or variable
# MPN_ANALYTICS_TOKEN, or MPN_INGEST_TOKEN). It is not stored in the repo.
# A runtime MPN_ANALYTICS_TOKEN env var still overrides this baked-in value.
if(NOT "$ENV{MPN_ANALYTICS_TOKEN}" STREQUAL "")
    set(MPN_ANALYTICS_TOKEN "$ENV{MPN_ANALYTICS_TOKEN}")
elseif(NOT "$ENV{MPN_INGEST_TOKEN}" STREQUAL "")
    set(MPN_ANALYTICS_TOKEN "$ENV{MPN_INGEST_TOKEN}")
else()
    set(MPN_ANALYTICS_TOKEN "")
endif()
if(NOT "$ENV{MPN_ANALYTICS_URL}" STREQUAL "")
    set(MPN_ANALYTICS_URL "$ENV{MPN_ANALYTICS_URL}")
else()
    set(MPN_ANALYTICS_URL "https://mpnstats.tabs.gay")
endif()
string(REPLACE "\\" "\\\\" MPN_ANALYTICS_TOKEN "${MPN_ANALYTICS_TOKEN}")
string(REPLACE "\"" "\\\"" MPN_ANALYTICS_TOKEN "${MPN_ANALYTICS_TOKEN}")
string(REPLACE "\\" "\\\\" MPN_ANALYTICS_URL "${MPN_ANALYTICS_URL}")
string(REPLACE "\"" "\\\"" MPN_ANALYTICS_URL "${MPN_ANALYTICS_URL}")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/generated/AnalyticsBuildConfig.hpp"
"#pragma once
#define MPN_ANALYTICS_TOKEN_DEFAULT \"${MPN_ANALYTICS_TOKEN}\"
#define MPN_ANALYTICS_URL_DEFAULT \"${MPN_ANALYTICS_URL}\"
")
target_include_directories(RMG PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

if (PORTABLE_INSTALL)
    if (WIN32)
        set(PP64_CLI_SOURCE "${CMAKE_SOURCE_DIR}/Data/pp64-cli/partyplanner64-cli-win.exe")
        set(PP64_CLI_NAME "partyplanner64-cli-win.exe")
    elseif(APPLE)
        if (EXISTS "${CMAKE_SOURCE_DIR}/Data/pp64-cli/partyplanner64-cli-macos")
            set(PP64_CLI_SOURCE "${CMAKE_SOURCE_DIR}/Data/pp64-cli/partyplanner64-cli-macos")
            set(PP64_CLI_NAME "partyplanner64-cli-macos")
        else()
            set(PP64_CLI_SOURCE "${CMAKE_SOURCE_DIR}/Data/pp64-cli/partyplanner64-cli-linux")
            set(PP64_CLI_NAME "partyplanner64-cli-linux")
        endif()
    else()
        set(PP64_CLI_SOURCE "${CMAKE_SOURCE_DIR}/Data/pp64-cli/partyplanner64-cli-linux")
        set(PP64_CLI_NAME "partyplanner64-cli-linux")
    endif()

    add_custom_command(TARGET RMG POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/Bin/${CMAKE_BUILD_TYPE}/Data/pp64-cli"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${PP64_CLI_SOURCE}"
            "${CMAKE_SOURCE_DIR}/Bin/${CMAKE_BUILD_TYPE}/Data/pp64-cli/${PP64_CLI_NAME}"
        COMMENT "Copying PartyPlanner64 CLI extras"
    )
endif()

if (APPLE AND PORTABLE_INSTALL)
    set_target_properties(RMG PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.marioparty.mupen"
        MACOSX_BUNDLE_BUNDLE_NAME "Mupen MPN"
        MACOSX_BUNDLE_EXECUTABLE_NAME "Mupen-MPN"
        MACOSX_BUNDLE_INFO_STRING "Mupen MPN N64 Emulator"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${GIT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${GIT_VERSION}"
        MACOSX_BUNDLE_COPYRIGHT "Copyright (c) Mupen MPN contributors"
        MACOSX_BUNDLE_ICON_FILE RMG.icns
    )

    set(RMG_MAC_ICON ${CMAKE_CURRENT_SOURCE_DIR}/UserInterface/Resource/RMG.icns)
    target_sources(RMG PRIVATE ${RMG_MAC_ICON})
    set_source_files_properties(${RMG_MAC_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
endif()

target_link_libraries(RMG 
    RMG-Core
    imgui
)

# needed for dynamically linked RMG-Core
if (PORTABLE_INSTALL)
    if (APPLE)
        set_target_properties(RMG PROPERTIES
            INSTALL_RPATH "@executable_path/../Frameworks;@loader_path"
        )
    else()
        set_target_properties(RMG PROPERTIES
            INSTALL_RPATH "$ORIGIN"
        )
    endif()
endif(PORTABLE_INSTALL)

target_include_directories(RMG PRIVATE 
    ${CMAKE_CURRENT_BINARY_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../
    ${IMGUI_DIR}
)

# QVulkanInstance includes <vulkan/vulkan.h>. MacPorts/Homebrew Qt may
# have the Qt header only if vulkan headers are also on the include path.
if (Vulkan_INCLUDE_DIR)
    target_include_directories(RMG PRIVATE ${Vulkan_INCLUDE_DIR})
endif()

target_link_libraries(RMG Qt6::Gui Qt6::Widgets Qt6::Network)

if (UNIX AND NOT APPLE)
    target_link_libraries(RMG Qt6::DBus)
endif()

if (APPLE)
    target_link_libraries(RMG "-framework IOKit" "-framework CoreFoundation")
    add_dependencies(RMG angle_static)
    target_include_directories(RMG PRIVATE ${ANGLE_INCLUDE_DIR})
    target_link_libraries(RMG angle_static)
endif()

if (UPDATER)
    target_link_libraries(RMG Qt6::Network)
endif(UPDATER)

if (KCA_DRAG_DROP)
    target_link_libraries(RMG KF6::CoreAddons)
endif(KCA_DRAG_DROP)

if (NETPLAY)
    target_link_libraries(RMG Qt6::Network enet juice)
    if (WIN32)
        target_link_libraries(RMG ws2_32 winmm)
    endif()
    if (LIBDATACHANNEL_EXTERNAL_TARGET)
        target_link_libraries(RMG ${LIBDATACHANNEL_EXTERNAL_TARGET})
        target_include_directories(RMG PRIVATE ${LIBDATACHANNEL_INCLUDE_DIR})
    elseif (TARGET libdatachannel::libdatachannel)
        target_link_libraries(RMG libdatachannel::libdatachannel)
    elseif (TARGET LibDataChannel::LibDataChannel)
        target_link_libraries(RMG LibDataChannel::LibDataChannel)
    endif()
endif(NETPLAY)

