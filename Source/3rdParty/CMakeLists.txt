#
# 3rdParty CMakeLists.txt
#
include(ExternalProject)
find_package(Git REQUIRED)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(BUILD_EXAMPLES OFF CACHE BOOL "Build example apps" FORCE)
if (DISCORD_RPC)
    add_subdirectory(discord-rpc)
endif(DISCORD_RPC)

set(M64P_CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-core)
if(WIN32)
    set(SO_EXT "dll")
    set(GCA_LIB "mupen64plus_input_gca.${SO_EXT}")
    set(CORE_FILE "mupen64plus.dll")
elseif(APPLE)
    set(SO_EXT "dylib")
    set(GCA_LIB "libmupen64plus_input_gca.${SO_EXT}")
    set(CORE_FILE "libmupen64plus.dylib")
else()
    set(SO_EXT "so")
    set(GCA_LIB "libmupen64plus_input_gca.${SO_EXT}")
    set(CORE_FILE "libmupen64plus.so")
endif()

set(BASE_CMAKE_CONFIGURE_ARGS -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE} 
    -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER} -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}
    -DCMAKE_C_FLAGS=${CMAKE_C_FLAGS} -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS})
if (APPLE)
    if (CMAKE_OSX_ARCHITECTURES)
        list(APPEND BASE_CMAKE_CONFIGURE_ARGS -DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES})
    endif()
    if (CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND BASE_CMAKE_CONFIGURE_ARGS -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET})
    endif()
    if (CMAKE_PREFIX_PATH)
        list(APPEND BASE_CMAKE_CONFIGURE_ARGS -DCMAKE_PREFIX_PATH=${CMAKE_PREFIX_PATH})
    endif()
    list(APPEND BASE_CMAKE_CONFIGURE_ARGS
        -DCMAKE_SHARED_LINKER_FLAGS_INIT=-Wl,-headerpad_max_install_names
        -DCMAKE_EXE_LINKER_FLAGS_INIT=-Wl,-headerpad_max_install_names
        -DCMAKE_MODULE_LINKER_FLAGS_INIT=-Wl,-headerpad_max_install_names)
    if (CMAKE_OSX_ARCHITECTURES MATCHES "x86_64" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
        set(MAKE_HOST_CPU "x86_64")
    elseif (CMAKE_OSX_ARCHITECTURES MATCHES "arm64" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "x86_64")
        set(MAKE_HOST_CPU "arm64")
    endif()
endif()
if (MAKE_HOST_CPU)
    set(MAKE_HOST_CPU_ARG "HOST_CPU=${MAKE_HOST_CPU}")
else()
    set(MAKE_HOST_CPU_ARG "")
endif()
if (USE_CCACHE)
    set(CMAKE_CONFIGURE_ARGS ${BASE_CMAKE_CONFIGURE_ARGS} -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DCMAKE_C_COMPILER_LAUNCHER=ccache)
    set(MAKE_CC_COMPILER "ccache ${CMAKE_C_COMPILER}")
    set(MAKE_CXX_COMPILER "ccache ${CMAKE_CXX_COMPILER}")
else(USE_CCACHE)
    set(CMAKE_CONFIGURE_ARGS ${BASE_CMAKE_CONFIGURE_ARGS})
    set(MAKE_CC_COMPILER "${CMAKE_C_COMPILER}")
    set(MAKE_CXX_COMPILER "${CMAKE_CXX_COMPILER}")
endif(USE_CCACHE)

# use sub-make when available
if ("${CMAKE_GENERATOR}" STREQUAL "Unix Makefiles" OR
    "${CMAKE_GENERATOR}" STREQUAL "MSYS Makefiles")
    set(MAKE_CMD "$(MAKE)")
else()
    set(MAKE_CMD "make")
endif()

if ("${CMAKE_C_FLAGS}" STREQUAL "")
    set(MAKE_OPTFLAGS "-O3")
else()
    set(MAKE_OPTFLAGS "${CMAKE_C_FLAGS}")
endif()

if ("${CMAKE_BUILD_TYPE}" STREQUAL "RelWithDebInfo")
    set(MAKE_DEBUG "0")
    set(MAKE_OPTFLAGS "${MAKE_OPTFLAGS} -g")
elseif ("${CMAKE_BUILD_TYPE}" STREQUAL "Debug")
    set(MAKE_DEBUG "1")
else()
    set(MAKE_DEBUG "0")
endif()

# TODO: when SDL3_net has made a release,
# remove the vendored SDL3_net
set(SDL3NET_DIR ${CMAKE_CURRENT_SOURCE_DIR}/SDL_net)
set(SDL3NET_SOURCES
    ${SDL3NET_DIR}/src/SDL_net.c
)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED sdl3)
add_library(SDL3_net STATIC ${SDL3NET_SOURCES})
target_include_directories(SDL3_net PRIVATE
    ${SDL3NET_DIR}/include
    ${SDL3_INCLUDE_DIRS}
)
string(JOIN " " SDL3_CFLAGS_STR ${SDL3_CFLAGS})
set(SDL3NET_CFLAGS "-DUSE_SDL3NET -I${SDL3NET_DIR}/include ${SDL3_CFLAGS_STR}")
# for some reason MingW needs SDL3 to be linked after SDL3_net,
# else we get a lot of missing symbol errors, should be harmless
# on other platforms
set(SDL3NET_LDLIBS "$<TARGET_FILE:SDL3_net> -l${SDL3_LIBRARIES}")
if (WIN32)
    set(SDL3NET_LDLIBS "${SDL3NET_LDLIBS} -liphlpapi -lws2_32")
endif (WIN32)

ExternalProject_Add(mupen64plus-core
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-core/

    CONFIGURE_COMMAND ""
    INSTALL_COMMAND ""

    BUILD_COMMAND ${MAKE_CMD} all -f ${M64P_CORE_DIR}/projects/unix/Makefile 
        SRCDIR=${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-core/src 
        SUBDIR=${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-core/subprojects 
        OSD=0 NEW_DYNAREC=1 NO_ASM=$<BOOL:${NO_ASM}> 
        KEYBINDINGS=0 ACCURATE_FPU=0 VULKAN=0 NETPLAY=$<BOOL:${NETPLAY}> 
        TARGET=${CORE_FILE} DEBUG=${MAKE_DEBUG}
        CC=${MAKE_CC_COMPILER} CXX=${MAKE_CXX_COMPILER}
        OPTFLAGS=${MAKE_OPTFLAGS} ${MAKE_HOST_CPU_ARG}
        # TODO: when SDL3_net has made a release,
        # remove the vendored SDL3_net
        "SDLNET_CFLAGS=${SDL3NET_CFLAGS}" "SDLNET_LDLIBS=${SDL3NET_LDLIBS}"
    BUILD_IN_SOURCE False
    BUILD_ALWAYS True
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-core

    BUILD_BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-core/${CORE_FILE}
    DEPENDS SDL3_net
)

set(APIDIR "${CMAKE_SOURCE_DIR}/Source/3rdParty/mupen64plus-core/src/api")

ExternalProject_Add(mupen64plus-rsp-cxd4
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-rsp-cxd4/

    CONFIGURE_COMMAND ""
    INSTALL_COMMAND ""

    BUILD_COMMAND ${MAKE_CMD} all -f ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-rsp-cxd4/projects/unix/Makefile
        SRCDIR=${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-rsp-cxd4
        APIDIR=${APIDIR} DEBUG=${MAKE_DEBUG} POSTFIX= 
        CC=${MAKE_CC_COMPILER} CXX=${MAKE_CXX_COMPILER}
        OPTFLAGS=${MAKE_OPTFLAGS} ${MAKE_HOST_CPU_ARG}
    BUILD_IN_SOURCE False
    BUILD_ALWAYS True
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-rsp-cxd4

    BUILD_BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-rsp-cxd4/mupen64plus-rsp-cxd4.${SO_EXT}
)

ExternalProject_Add(mupen64plus-rsp-hle
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-rsp-hle/

    CONFIGURE_COMMAND ""
    INSTALL_COMMAND ""

    BUILD_COMMAND ${MAKE_CMD} all -f ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-rsp-hle/projects/unix/Makefile
        SRCDIR=${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-rsp-hle/src
        APIDIR=${APIDIR} DEBUG=${MAKE_DEBUG}
        CC=${MAKE_CC_COMPILER} CXX=${MAKE_CXX_COMPILER}
        OPTFLAGS=${MAKE_OPTFLAGS} ${MAKE_HOST_CPU_ARG}
    BUILD_IN_SOURCE False
    BUILD_ALWAYS True
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-rsp-hle

    BUILD_BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-rsp-hle/mupen64plus-rsp-hle.${SO_EXT}
)

ExternalProject_Add(mupen64plus-input-raphnetraw
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-input-raphnetraw/

    CONFIGURE_COMMAND ""
    INSTALL_COMMAND ""

    BUILD_COMMAND ${MAKE_CMD} all -f ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-input-raphnetraw/projects/unix/Makefile
        SRCDIR=${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-input-raphnetraw/src
        APIDIR=${APIDIR} DEBUG=${MAKE_DEBUG}
        CC=${MAKE_CC_COMPILER} CXX=${MAKE_CXX_COMPILER}
        OPTFLAGS=${MAKE_OPTFLAGS} ${MAKE_HOST_CPU_ARG}
    BUILD_IN_SOURCE False
    BUILD_ALWAYS True
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-input-raphnetraw

    BUILD_BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-input-raphnetraw/mupen64plus-input-raphnetraw.${SO_EXT}
)

set(GLIDEN64_DIR "${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-video-GLideN64")
set(GLIDEN64_BUILD_DIR "${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-video-GLideN64")
set(GLIDEN64_CUSTOM_INI "${GLIDEN64_DIR}/ini/GLideN64.custom.ini")
set(GLIDEN64_CMAKE_ARGS -DMUPENPLUSAPI=ON -DMUPENPLUSAPI_GLIDENUI=ON -DGLIDENUI_QT6=ON -DUSE_IPO=OFF -DUSE_SYSTEM_LIBS=ON -DNO_OSD=ON ${CMAKE_CONFIGURE_ARGS})

if (APPLE)
    add_subdirectory(angle-project)

    list(APPEND GLIDEN64_CMAKE_ARGS
        -DEGL=ON
        -DANGLE_INCLUDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/angle/include
        -DANGLE_STATIC_LIBRARY=${CMAKE_CURRENT_BINARY_DIR}/angle-project/angle-cmake/libangle_static.a
        -DANGLE_SPIRV_TOOLS_LIBRARY=${CMAKE_CURRENT_BINARY_DIR}/angle-project/angle-cmake/spirv-tools/source/libSPIRV-Tools.a
    )

    set(ANGLE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/angle/include" PARENT_SCOPE)
endif()
# taken from GLideN64's CMakeLists.txt
if("${CMAKE_BUILD_TYPE}" STREQUAL "Release" OR
    "${CMAKE_BUILD_TYPE}" STREQUAL "MinSizeRel" OR
    "${CMAKE_BUILD_TYPE}" STREQUAL "RelWithDebInfo")
    set(GLIDEN64_BUILD_TYPE Release)
elseif("${CMAKE_BUILD_TYPE}" STREQUAL "Debug")
    set(GLIDEN64_BUILD_TYPE Debug)
endif()

if (USE_ANGRYLION)
    ExternalProject_Add(mupen64plus-video-angrylion-plus
        SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-video-angrylion-plus

        INSTALL_COMMAND ""

        BUILD_IN_SOURCE False
        BUILD_ALWAYS True
        CMAKE_ARGS -DBUILD_MUPEN64PLUS=ON -DBUILD_PROJECT64=OFF -DUSE_QT5=OFF -DUSE_IPO=OFF ${CMAKE_CONFIGURE_ARGS}
        BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-video-angrylion-plus

        BUILD_BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-video-angrylion-plus/mupen64plus-video-angrylion-plus.${SO_EXT}
    )
endif(USE_ANGRYLION)

if (APPLE)
    set(GLIDEN64_EXTERNAL_DEPENDS angle_static SPIRV-Tools-static)
else()
    set(GLIDEN64_EXTERNAL_DEPENDS "")
endif()

ExternalProject_Add(mupen64plus-video-GLideN64
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-video-GLideN64

    INSTALL_COMMAND ""

    BUILD_IN_SOURCE False
    BUILD_ALWAYS True
    CMAKE_ARGS ${GLIDEN64_CMAKE_ARGS}
    DEPENDS ${GLIDEN64_EXTERNAL_DEPENDS}

    SOURCE_SUBDIR ./src/
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-video-GLideN64

    BUILD_BYPRODUCTS ${GLIDEN64_BUILD_DIR}/plugin/${GLIDEN64_BUILD_TYPE}/mupen64plus-video-GLideN64.${SO_EXT}
)

ExternalProject_Add(mupen64plus-video-parallel
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-video-parallel

    INSTALL_COMMAND ""

    BUILD_IN_SOURCE False
    BUILD_ALWAYS True
    CMAKE_ARGS -DCONFIG_GUI=ON -DUSE_IPO=OFF ${CMAKE_CONFIGURE_ARGS}
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-video-parallel

    BUILD_BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/mupen64plus-video-parallel/mupen64plus-video-parallel.${SO_EXT}
)

set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/imgui)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp 
    ${IMGUI_DIR}/imgui_widgets.cpp 
    ${IMGUI_DIR}/imgui.cpp 
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.h 
    ${IMGUI_DIR}/backends/imgui_impl_opengl3_loader.h 
)
add_library(imgui STATIC ${IMGUI_SOURCES})
set_target_properties(imgui PROPERTIES
    CXX_STANDARD 11
    CXX_STANDARD_REQUIRED ON
)
target_include_directories(imgui PRIVATE ${IMGUI_DIR})
if(APPLE)
    target_compile_definitions(imgui PRIVATE IMGUI_IMPL_OPENGL_ES3)
endif()

set(SDL_GAMECONTROLLERDB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/SDL_GameControllerDB)
set(SDL_GAMECONTROLLERDB_BUILD_DIR ${CMAKE_CURRENT_BINARY_DIR}/SDL_GameControllerDB)
set(SDL_GAMECONTROLLERDB_SOURCES_IN
    ${SDL_GAMECONTROLLERDB_DIR}/gamecontrollerdb.txt
)
set(SDL_GAMECONTROLLERDB_SOURCES_OUT
    ${SDL_GAMECONTROLLERDB_BUILD_DIR}/gamecontrollerdb.txt
)
ExternalProject_Add(SDL_GameControllerDB
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/SDL_GameControllerDB

    CONFIGURE_COMMAND ${CMAKE_COMMAND} -E make_directory ${SDL_GAMECONTROLLERDB_BUILD_DIR}
    BUILD_COMMAND ${CMAKE_COMMAND} -E copy ${SDL_GAMECONTROLLERDB_SOURCES_IN} ${SDL_GAMECONTROLLERDB_SOURCES_OUT}
    INSTALL_COMMAND ""

    BUILD_BYPRODUCTS ${SDL_GAMECONTROLLERDB_SOURCES_OUT}
)

# libdatachannel integration (for WebRTC P2P netplay)
if (NETPLAY)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

    set(_ENET_DIR "${CMAKE_CURRENT_SOURCE_DIR}/enet")
    if (EXISTS "${_ENET_DIR}/CMakeLists.txt")
        # enet 1.3.18+ installs to lib/static; skip that — we only link it statically.
        set(_ENET_SKIP_INSTALL_RULES "${CMAKE_SKIP_INSTALL_RULES}")
        set(CMAKE_SKIP_INSTALL_RULES TRUE)
        add_subdirectory(enet)
        set(CMAKE_SKIP_INSTALL_RULES "${_ENET_SKIP_INSTALL_RULES}")
        # CMAKE_SKIP_INSTALL_RULES still leaves a parent include() of
        # enet/cmake_install.cmake; provide a no-op so `cmake --install` works.
        if (NOT EXISTS "${CMAKE_CURRENT_BINARY_DIR}/enet/cmake_install.cmake")
            file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/enet/cmake_install.cmake"
                "# Install rules intentionally skipped for bundled enet\n")
        endif()
        # enet 1.3.x only calls include_directories(); that does not propagate to
        # dependents linking the target, so <enet/enet.h> would be missing.
        target_include_directories(enet PUBLIC "$<BUILD_INTERFACE:${_ENET_DIR}/include>")
    else()
        find_package(PkgConfig QUIET)
        if (PkgConfig_FOUND)
            pkg_check_modules(LIBENET libenet)
        endif()
        if (LIBENET_FOUND)
            add_library(enet INTERFACE IMPORTED GLOBAL)
            target_include_directories(enet INTERFACE ${LIBENET_INCLUDE_DIRS})
            target_link_libraries(enet INTERFACE ${LIBENET_LINK_LIBRARIES})
        else()
            include(FetchContent)
            FetchContent_Declare(
                enet
                GIT_REPOSITORY https://github.com/lsalzman/enet.git
                GIT_TAG v1.3.18
            )
            set(_ENET_SKIP_INSTALL_RULES "${CMAKE_SKIP_INSTALL_RULES}")
            set(CMAKE_SKIP_INSTALL_RULES TRUE)
            FetchContent_MakeAvailable(enet)
            set(CMAKE_SKIP_INSTALL_RULES "${_ENET_SKIP_INSTALL_RULES}")
            FetchContent_GetProperties(enet SOURCE_DIR _ENET_FETCH_DIR BINARY_DIR _ENET_FETCH_BIN)
            if (DEFINED _ENET_FETCH_BIN AND NOT EXISTS "${_ENET_FETCH_BIN}/cmake_install.cmake")
                file(WRITE "${_ENET_FETCH_BIN}/cmake_install.cmake"
                    "# Install rules intentionally skipped for bundled enet\n")
            endif()
            if (TARGET enet AND _ENET_FETCH_DIR)
                target_include_directories(enet PUBLIC "$<BUILD_INTERFACE:${_ENET_FETCH_DIR}/include>")
            endif()
        endif()
    endif()

    set(ENET_EXTERNAL_TARGET enet PARENT_SCOPE)

    # Same libjuice commit libdatachannel 9ddf889 vendors (5948a416). Built once
    # so RMG can open ICE agents directly. Prefer a tree already on disk: the
    # Flatpak manifest unpacks it before configure, where git clone has no
    # network. The libdatachannel submodule is the same commit.
    #
    # macOS poll() reports POLLERR when any losing ICE candidate gets an ICMP
    # unreachable. libjuice 5948a416 then fails the whole agent, including a
    # pair that already connected. Clear that socket error and keep going.
    function(rmg_patch_libjuice_udp_pollerr source_dir)
        set(conn_thread "${source_dir}/src/conn_thread.c")
        if (NOT EXISTS "${conn_thread}")
            message(FATAL_ERROR "libjuice conn_thread.c not found at ${conn_thread}")
        endif()
        file(READ "${conn_thread}" contents)
        if (contents MATCHES "Ignoring UDP socket error")
            return()
        endif()
        set(old_poll "\tif (pfd->revents & POLLNVAL || pfd->revents & POLLERR) {\n\t\tJLOG_ERROR(\"Error when polling socket\");\n\t\tagent_conn_fail(agent);\n\t\tmutex_unlock(&conn_impl->mutex);\n\t\treturn -1;\n\t}")
        set(new_poll "\tif (pfd->revents & POLLNVAL) {\n\t\tJLOG_ERROR(\"Error when polling socket\");\n\t\tagent_conn_fail(agent);\n\t\tmutex_unlock(&conn_impl->mutex);\n\t\treturn -1;\n\t}\n\n\t/* ICMP unreachable on a losing candidate sets POLLERR and must not\n\t   fail an agent that still has a working pair. */\n\tif (pfd->revents & POLLERR) {\n\t\tint sock_err = 0;\n\t\tsocklen_t sock_err_len = sizeof(sock_err);\n\t\tgetsockopt(conn_impl->sock, SOL_SOCKET, SO_ERROR, (char *)&sock_err, &sock_err_len);\n\t\tJLOG_DEBUG(\"Ignoring UDP socket error, errno=%d\", sock_err);\n\t\tpfd->revents &= ~POLLERR;\n\t}")
        set(old_recv "\t\tif (sockerrno == SEAGAIN || sockerrno == SEWOULDBLOCK) {\n\t\t\tJLOG_VERBOSE(\"No more datagrams to receive\");\n\t\t\treturn 0;\n\t\t}\n\t\tJLOG_ERROR(\"recvfrom failed, errno=%d\", sockerrno);")
        set(new_recv "\t\tif (sockerrno == SEAGAIN || sockerrno == SEWOULDBLOCK) {\n\t\t\tJLOG_VERBOSE(\"No more datagrams to receive\");\n\t\t\treturn 0;\n\t\t}\n\t\tif (sockerrno == SECONNREFUSED || sockerrno == SECONNRESET || sockerrno == SENETUNREACH ||\n\t\t    sockerrno == SENETRESET) {\n\t\t\tJLOG_DEBUG(\"Ignoring UDP receive error, errno=%d\", sockerrno);\n\t\t\treturn 0;\n\t\t}\n#ifndef _WIN32\n\t\tif (sockerrno == EHOSTUNREACH || sockerrno == EHOSTDOWN || sockerrno == ENETDOWN) {\n\t\t\tJLOG_DEBUG(\"Ignoring UDP receive error, errno=%d\", sockerrno);\n\t\t\treturn 0;\n\t\t}\n#endif\n\t\tJLOG_ERROR(\"recvfrom failed, errno=%d\", sockerrno);")
        string(FIND "${contents}" "${old_poll}" poll_at)
        string(FIND "${contents}" "${old_recv}" recv_at)
        if (poll_at LESS 0 OR recv_at LESS 0)
            message(FATAL_ERROR "libjuice conn_thread.c at ${conn_thread} does not match the UDP POLLERR patch")
        endif()
        string(REPLACE "${old_poll}" "${new_poll}" contents "${contents}")
        string(REPLACE "${old_recv}" "${new_recv}" contents "${contents}")
        file(WRITE "${conn_thread}" "${contents}")
        message(STATUS "Patched libjuice UDP POLLERR handling in ${conn_thread}")
    endfunction()

    set(NO_TESTS ON)
    set(NO_SERVER ON)
    set(_LIBJUICE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libjuice")
    if (NOT EXISTS "${_LIBJUICE_DIR}/CMakeLists.txt")
        set(_LIBJUICE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libdatachannel/deps/libjuice")
    endif()
    if (EXISTS "${_LIBJUICE_DIR}/CMakeLists.txt")
        rmg_patch_libjuice_udp_pollerr("${_LIBJUICE_DIR}")
        set(_LIBJUICE_SKIP_INSTALL_RULES "${CMAKE_SKIP_INSTALL_RULES}")
        set(CMAKE_SKIP_INSTALL_RULES TRUE)
        add_subdirectory("${_LIBJUICE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/libjuice")
        set(CMAKE_SKIP_INSTALL_RULES "${_LIBJUICE_SKIP_INSTALL_RULES}")
        if (NOT EXISTS "${CMAKE_CURRENT_BINARY_DIR}/libjuice/cmake_install.cmake")
            file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/libjuice/cmake_install.cmake"
                "# Install rules intentionally skipped for bundled libjuice\n")
        endif()
    else()
        include(FetchContent)
        FetchContent_Declare(
            libjuice
            GIT_REPOSITORY https://github.com/paullouisageneau/libjuice.git
            GIT_TAG 5948a4162d37bc213d6051b67ee2876ccc5a99a6
        )
        FetchContent_GetProperties(libjuice)
        if (NOT libjuice_POPULATED)
            FetchContent_Populate(libjuice)
            FetchContent_GetProperties(libjuice)
        endif()
        rmg_patch_libjuice_udp_pollerr("${libjuice_SOURCE_DIR}")
        add_subdirectory("${libjuice_SOURCE_DIR}" "${libjuice_BINARY_DIR}")
    endif()
    unset(NO_TESTS)
    unset(NO_SERVER)
    if (TARGET juice)
        set_target_properties(juice PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()

    set(LIBDATACHANNEL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libdatachannel")
    
    # MinGW-specific flags for libdatachannel
    set(LIBDATACHANNEL_CMAKE_ARGS ${CMAKE_CONFIGURE_ARGS})
    
    if (WIN32 AND MINGW)
        # MinGW on Windows needs special handling
        list(APPEND LIBDATACHANNEL_CMAKE_ARGS
            -DCMAKE_SYSTEM_NAME=Windows
            -DCMAKE_RC_COMPILER="${CMAKE_RC_COMPILER}"
        )
    endif()
    
    # Always prefer system OpenSSL, nlohmann-json, and libSRTP
    # Disable examples/tests to avoid unnecessary example linking failures
    list(APPEND LIBDATACHANNEL_CMAKE_ARGS
        -DUSE_GNUTLS=OFF
        -DUSE_MBEDTLS=OFF
        -DUSE_OPENSSL=ON
        -DUSE_SYSTEM_SRTP=ON
        -DNO_EXAMPLES=ON
        -DNO_TESTS=ON
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    )

    # libdatachannel defaults to shared libs; RMG links the static archive on Unix
    # and MSVC. MinGW keeps shared so we get libdatachannel.dll + libdatachannel.dll.a.
    if (NOT (WIN32 AND MINGW))
        list(APPEND LIBDATACHANNEL_CMAKE_ARGS -DBUILD_SHARED_LIBS=OFF)
    endif()

    set(_LIBDATACHANNEL_BINDIR "${CMAKE_CURRENT_BINARY_DIR}/libdatachannel")
    set(_LIBDATACHANNEL_A "${_LIBDATACHANNEL_BINDIR}/libdatachannel.a")
    set(_LIBDATACHANNEL_LIB "${_LIBDATACHANNEL_BINDIR}/libdatachannel.lib")
    set(_LIBDATACHANNEL_DLL_A "${_LIBDATACHANNEL_BINDIR}/libdatachannel.dll.a")
    set(_LIBDATACHANNEL_DLL "${_LIBDATACHANNEL_BINDIR}/libdatachannel.dll")
    # Bundled static deps produced by the ExternalProject (must be BUILD_BYPRODUCTS
    # or Ninja has no rule when RMG-Core links these paths).
    set(_LIBJUICE_A "${_LIBDATACHANNEL_BINDIR}/deps/libjuice/libjuice.a")
    set(_LIBUSRSCTP_A "${_LIBDATACHANNEL_BINDIR}/deps/usrsctp/usrsctplib/libusrsctp.a")
    set(_LIBJUICE_LIB "${_LIBDATACHANNEL_BINDIR}/deps/libjuice/juice.lib")
    set(_LIBUSRSCTP_LIB "${_LIBDATACHANNEL_BINDIR}/deps/usrsctp/usrsctplib/usrsctp.lib")
    
    ExternalProject_Add(libdatachannel
        SOURCE_DIR ${LIBDATACHANNEL_DIR}
        
        INSTALL_COMMAND ""
        
        BUILD_IN_SOURCE False
        BUILD_ALWAYS False
        CMAKE_ARGS ${LIBDATACHANNEL_CMAKE_ARGS}
        BINARY_DIR ${_LIBDATACHANNEL_BINDIR}
        
        BUILD_BYPRODUCTS
            ${_LIBDATACHANNEL_A}
            ${_LIBDATACHANNEL_LIB}
            ${_LIBDATACHANNEL_DLL_A}
            ${_LIBDATACHANNEL_DLL}
            ${_LIBJUICE_A}
            ${_LIBUSRSCTP_A}
            ${_LIBJUICE_LIB}
            ${_LIBUSRSCTP_LIB}
    )
    
    # Create imported library target for linking
    add_library(libdatachannel_external STATIC IMPORTED GLOBAL)
    add_dependencies(libdatachannel_external libdatachannel)
    
    # Handle platform-specific library naming
    if (WIN32 AND MINGW)
        # MinGW uses .dll.a for import libraries
        set_target_properties(libdatachannel_external PROPERTIES
            IMPORTED_LOCATION "${_LIBDATACHANNEL_DLL_A}"
        )
    elseif (WIN32)
        # MSVC uses .lib
        set_target_properties(libdatachannel_external PROPERTIES
            IMPORTED_LOCATION "${_LIBDATACHANNEL_LIB}"
        )
    else()
        # Unix-like systems use .a
        set_target_properties(libdatachannel_external PROPERTIES
            IMPORTED_LOCATION "${_LIBDATACHANNEL_A}"
        )
    endif()
    
    # Set include directories
    set_target_properties(libdatachannel_external PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${LIBDATACHANNEL_DIR}/include"
    )

    # Static libdatachannel does not carry bundled deps or OpenSSL/libSRTP; propagate them.
    if (NOT (WIN32 AND MINGW))
        list(APPEND CMAKE_MODULE_PATH "${LIBDATACHANNEL_DIR}/cmake/Modules")
        find_package(OpenSSL REQUIRED)
        find_package(Threads REQUIRED)
        find_package(libSRTP REQUIRED)
        if (NOT TARGET libSRTP::srtp2)
            add_library(libSRTP::srtp2 UNKNOWN IMPORTED)
            set_target_properties(libSRTP::srtp2 PROPERTIES
                INTERFACE_INCLUDE_DIRECTORIES "${SRTP_INCLUDE_DIRS}"
                IMPORTED_LINK_INTERFACE_LANGUAGES C
                IMPORTED_LOCATION "${SRTP_LIBRARIES}")
        endif()
        if (WIN32)
            set(_LIBDATACHANNEL_JUICE_LIB "${_LIBJUICE_LIB}")
            set(_LIBDATACHANNEL_USRSCTP_LIB "${_LIBUSRSCTP_LIB}")
        else()
            set(_LIBDATACHANNEL_JUICE_LIB "${_LIBJUICE_A}")
            set(_LIBDATACHANNEL_USRSCTP_LIB "${_LIBUSRSCTP_A}")
        endif()
        set(_LIBDATACHANNEL_DEPS
            OpenSSL::SSL
            libSRTP::srtp2
            Threads::Threads
            "${_LIBDATACHANNEL_USRSCTP_LIB}"
        )
        set_target_properties(libdatachannel_external PROPERTIES
            INTERFACE_LINK_LIBRARIES "${_LIBDATACHANNEL_DEPS}"
        )
        target_link_libraries(libdatachannel_external INTERFACE juice)
    endif()
    
endif(NETPLAY)

ExternalProject_Get_property(mupen64plus-core BUILD_BYPRODUCTS)
set(MUPEN64PLUSCORE_LIB ${BUILD_BYPRODUCTS} PARENT_SCOPE)
set(MUPEN64PLUSCORE_INI ${M64P_CORE_DIR}/data/mupen64plus.ini PARENT_SCOPE)

ExternalProject_Get_property(mupen64plus-rsp-cxd4 BUILD_BYPRODUCTS)
set(MUPEN64PLUS_PLUGIN_RSP_CXD4 ${BUILD_BYPRODUCTS} PARENT_SCOPE)

ExternalProject_Get_property(mupen64plus-rsp-hle BUILD_BYPRODUCTS)
set(MUPEN64PLUS_PLUGIN_RSP_HLE ${BUILD_BYPRODUCTS} PARENT_SCOPE)

ExternalProject_Get_property(mupen64plus-input-raphnetraw BUILD_BYPRODUCTS)
set(MUPEN64PLUS_PLUGIN_INPUT_RAPHNET ${BUILD_BYPRODUCTS} PARENT_SCOPE)

if (USE_ANGRYLION)
    ExternalProject_Get_property(mupen64plus-video-angrylion-plus BUILD_BYPRODUCTS)
    set(MUPEN64PLUS_PLUGIN_GFX_ANGRYLION ${BUILD_BYPRODUCTS} PARENT_SCOPE)
endif(USE_ANGRYLION)

ExternalProject_Get_property(mupen64plus-video-GLideN64 BUILD_BYPRODUCTS)
set(MUPEN64PLUS_PLUGIN_GFX_GLIDEN64 ${BUILD_BYPRODUCTS} PARENT_SCOPE)
set(MUPEN64PLUS_PLUGIN_GFX_GLIDEN64_DATA ${GLIDEN64_CUSTOM_INI} PARENT_SCOPE)

ExternalProject_Get_property(mupen64plus-video-parallel BUILD_BYPRODUCTS)
set(MUPEN64PLUS_PLUGIN_GFX_PARALLEL ${BUILD_BYPRODUCTS} PARENT_SCOPE)

set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/imgui PARENT_SCOPE)

ExternalProject_Get_property(SDL_GameControllerDB BUILD_BYPRODUCTS)
set(SDL_GAMECONTROLLERDB ${BUILD_BYPRODUCTS} PARENT_SCOPE)

# libdatachannel exports
if (NETPLAY)
    set(LIBDATACHANNEL_EXTERNAL_TARGET libdatachannel_external PARENT_SCOPE)
    set(LIBDATACHANNEL_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libdatachannel/include" PARENT_SCOPE)
    
    if (WIN32 AND MINGW)
        set(LIBDATACHANNEL_LIBRARIES "${_LIBDATACHANNEL_DLL_A}" PARENT_SCOPE)
    elseif (WIN32)
        set(LIBDATACHANNEL_LIBRARIES "${_LIBDATACHANNEL_LIB}" PARENT_SCOPE)
    else()
        set(LIBDATACHANNEL_LIBRARIES "${_LIBDATACHANNEL_A}" PARENT_SCOPE)
    endif()
endif(NETPLAY)
