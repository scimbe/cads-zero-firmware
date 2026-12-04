cmake_minimum_required(VERSION 3.20)

# Toolchain files must be in place before project() runs, so the target is
# selected by pointing CMAKE_TOOLCHAIN_FILE at cmake/arm-none-eabi-gcc.cmake.
# Without it we build the host simulator and the unit tests.

project(cads-zero C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CADS_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
list(APPEND CMAKE_MODULE_PATH ${CADS_ROOT}/cmake)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

# SB121/SB122 on the Nucleo decide whether Arduino D11 lands on PA7 or PB5.
# See targets/itsboard/board.h and docs/HARDWARE.md.
set(CADS_SPI_MOSI_ON_PB5 0 CACHE STRING
    "1 after swapping SB121/SB122 so SPI1_MOSI uses PB5 and Ethernet keeps PA7")

if(CMAKE_SYSTEM_NAME STREQUAL "Generic")
    set(CADS_TARGET "itsboard")
else()
    set(CADS_TARGET "sim")
endif()
message(STATUS "CaDS Zero target: ${CADS_TARGET}")

# --- build profile (feature selection file) ------------------------------
#
# A profile is a plain text file of `app.<name> = on|off` lines (see
# profiles/*.profile) picking which of the CADS_APP_* options below build
# into the image - the declarative alternative to a long `cmake -D...`
# command line, meant for repeatable "this is what a minimal/full/whatever
# image contains" builds. Deliberately a SEPARATE file from the runtime
# /config.txt (modules/config): this one is read once, at CMake configure
# time, by the build machine - it has nothing to do with the flash
# filesystem or the board, and keeping the two apart keeps both simpler to
# read and reason about, per the project's own request.
#
# Mechanism: each recognised profile line FORCE-sets the matching CADS_APP_*
# cache variable, BEFORE that variable's own option() call below, and marks
# the profile file a configure dependency so editing it re-runs CMake. FORCE
# (rather than a plain cache set) is what makes switching or editing a profile
# in an existing build dir actually take effect - a plain set only applies to
# an uncached variable, so the first configure's value would stick. The
# consequence: with a profile active it is authoritative, and a -DCADS_APP_X
# on the command line does NOT override it (edit the profile instead); without
# a profile, -D and the ON defaults behave normally. Unknown lines/keys stop
# the configure with an error - a typo silently building the wrong image is
# worse. scripts/check_profile.py runs the same validation standalone (no
# CMake) plus dependency/RAM-fit checks, for reviewing a profile before a
# build cycle.
set(CADS_PROFILE "" CACHE FILEPATH "Path to a build profile (profiles/*.profile); empty = built-in defaults")
if(CADS_PROFILE)
    if(NOT EXISTS ${CADS_PROFILE})
        message(FATAL_ERROR "CADS_PROFILE '${CADS_PROFILE}' does not exist")
    endif()
    message(STATUS "CaDS Zero profile: ${CADS_PROFILE}")
    # Re-run configure whenever the profile file changes, so editing it (or
    # pointing CADS_PROFILE at a different file) actually takes effect on the
    # next `cmake --build` rather than being silently ignored.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CADS_PROFILE})
    file(STRINGS ${CADS_PROFILE} CADS_PROFILE_LINES)
    set(CADS_PROFILE_KNOWN_APPS
        settings about gpio netinfo filebrowser game netiperf nettools active)
    foreach(line ${CADS_PROFILE_LINES})
        string(REGEX REPLACE "#.*" "" line "${line}")
        string(STRIP "${line}" line)
        if(line STREQUAL "")
            continue()
        endif()
        # Grammar kept deliberately in lockstep with scripts/check_profile.py's
        # line_re: whitespace only around '=', values on|off|ON|OFF|1|0. Any
        # other line is a hard error, not a silent skip - a typo must not build
        # the wrong image.
        if(NOT line MATCHES "^app\\.([a-z_]+)[ \t]*=[ \t]*(on|off|ON|OFF|1|0)$")
            message(FATAL_ERROR "CADS_PROFILE: unrecognised line '${line}' (expected 'app.<name> = on|off')")
        endif()
        string(REGEX REPLACE "^app\\.([a-z_]+)[ \t]*=[ \t]*(on|off|ON|OFF|1|0)$" "\\1" CADS_PROFILE_APP "${line}")
        string(REGEX REPLACE "^app\\.([a-z_]+)[ \t]*=[ \t]*(on|off|ON|OFF|1|0)$" "\\2" CADS_PROFILE_VALUE "${line}")
        if(NOT CADS_PROFILE_APP IN_LIST CADS_PROFILE_KNOWN_APPS)
            message(FATAL_ERROR "CADS_PROFILE: unknown app '${CADS_PROFILE_APP}' in '${line}' - known: ${CADS_PROFILE_KNOWN_APPS}")
        endif()
        string(TOUPPER "${CADS_PROFILE_APP}" CADS_PROFILE_APP_UPPER)
        string(TOUPPER "${CADS_PROFILE_VALUE}" CADS_PROFILE_VALUE_UPPER)
        if(CADS_PROFILE_VALUE_UPPER STREQUAL "1")
            set(CADS_PROFILE_VALUE_UPPER "ON")
        elseif(CADS_PROFILE_VALUE_UPPER STREQUAL "0")
            set(CADS_PROFILE_VALUE_UPPER "OFF")
        endif()
        # FORCE, not a plain cache set: the profile is authoritative for the
        # apps it names. A plain `set(... CACHE)` only applies when the variable
        # is not already cached, which meant switching or editing a profile in
        # an EXISTING build dir was silently ignored (the value cached by the
        # first configure won). FORCE makes a profile change take effect on
        # reconfigure. The consequence, documented in the config reference: with
        # a profile active, a `-DCADS_APP_X=` on the command line does NOT
        # override it - to override one app, edit the profile. Without a profile
        # (CADS_PROFILE empty) the `-D` and the ON defaults behave as before.
        set(CADS_APP_${CADS_PROFILE_APP_UPPER} ${CADS_PROFILE_VALUE_UPPER} CACHE BOOL
            "Set by profile ${CADS_PROFILE}" FORCE)
        message(STATUS "  profile: CADS_APP_${CADS_PROFILE_APP_UPPER} = ${CADS_PROFILE_VALUE_UPPER}")
    endforeach()
endif()

# --- optional apps -------------------------------------------------------
# Which GUI apps end up in apps/menu - and therefore in the firmware at
# all - is a build-time choice, not baked in. A shipped image built for
# one purpose does not need every diagnostic/demo app this project has
# accumulated, and RAM/flash margin is tight enough (docs/ROADMAP.md's
# own repeated notes on the linker's 48K SRAM floor, most recently hit
# by a single new explorer command) that "just build everything" is not
# free. Desktop and the menu itself are not options here - they are the
# shell every other app is reached through, not an app in their own
# right. Every option defaults ON, so an unconfigured build stays exactly
# what it always was. With a CADS_PROFILE active (above), the profile is
# authoritative for the apps it names and these option() calls only supply
# the default for apps the profile did not mention; without a profile, a
# -DCADS_APP_X on the command line overrides the ON default as usual.
# Branch praktikum/start (student build): FILEBROWSER, GAME, ACTIVE and
# MARAUDER default OFF here, unlike main - the offensive M9 tools and the
# ESP32/WiFi bridge do not belong in a student image, and together with the
# lab's CCM placement of lwIP (modules/net/include/lwipopts.h) this frees the
# SRAM the lessons need (apps/rnlab/README.md, "RAM-Budget"). -D...=ON still
# turns any of them back on.
option(CADS_APP_SETTINGS "Include the Settings app" ON)
option(CADS_APP_ABOUT "Include the About app" ON)
option(CADS_APP_GPIO "Include the GPIO app" ON)
option(CADS_APP_NETINFO "Include the Network Info app" ON)
option(CADS_APP_FILEBROWSER "Include the file browser app" OFF)
option(CADS_APP_GAME "Include the Reflex Test game" OFF)
option(CADS_APP_NETIPERF "Include the iperf server/client app" ON)
option(CADS_APP_NETTOOLS "Include the network tools menu (ping/ARP/traceroute)" ON)
option(CADS_APP_ACTIVE "Include the Active Net Tools (M9) offensive suite" OFF)
option(CADS_APP_MARAUDER "Include the ESP32Marauder co-processor CLI bridge" OFF)
# The computer-networks lab (apps/rnlab, branch praktikum/start): network up
# at boot, the `lab` CLI command on UART and TCP :4242, and the RX/TX/IPv4
# hook points in modules/net (cads/net/rnlab_hooks.h). OFF builds none of it
# and leaves the net driver's RX/TX path exactly as before.
option(CADS_APP_RNLAB "Include the computer-networks lab framework (apps/rnlab)" ON)
# The weather station of lab L11 (apps/wetter): an apps-menu entry that
# fetches current weather over HTTP. Built on apps/rnlab (L10's HTTP client,
# L11's controller logic), so it follows CADS_APP_RNLAB down.
option(CADS_APP_WETTER "Include the weather station app (apps/wetter, lab L11)" ON)
if(CADS_APP_WETTER AND NOT CADS_APP_RNLAB)
    message(STATUS "CADS_APP_WETTER needs CADS_APP_RNLAB - weather app left out")
    set(CADS_APP_WETTER OFF)
endif()
# lwIP's stats counters (lwip/stats.h) for the lab - RAM-only cost, checked
# against scripts/check_ram_budget.py. Only meaningful with CADS_APP_RNLAB.
option(CADS_RNLAB_LWIP_STATS "Enable lwIP stats counters for apps/rnlab" ON)
# L08/L09: lwIP TCP_WND / TCP_SND_BUF in multiples of TCP_MSS.
# Defaults are the values main uses (8 / 4); ranges 2..32 and 2..16.
set(CADS_RNLAB_TCP_WND_MSS 8 CACHE STRING "apps/rnlab: TCP_WND in multiples of TCP_MSS (2..32)")
set(CADS_RNLAB_TCP_SND_BUF_MSS 4 CACHE STRING "apps/rnlab: TCP_SND_BUF in multiples of TCP_MSS (2..16)")
# TCP_MSS itself: 536 (lwIP's default, what main runs) or 1460 (1500-byte MTU).
set(CADS_RNLAB_TCP_MSS 536 CACHE STRING "apps/rnlab: TCP_MSS in bytes (536|1460)")
set_property(CACHE CADS_RNLAB_TCP_MSS PROPERTY STRINGS 536 1460)
# Ethernet RX DMA ring depth (hal_eth_mac.c). 8 = main; up to 32, each
# descriptor is 1536 B of SRAM (DMA - never CCM).
set(CADS_RNLAB_ETH_RX_COUNT 8 CACHE STRING "apps/rnlab: Ethernet RX descriptors (4..32)")

# --- warnings ----------------------------------------------------------------
# Firmware that silently truncates an integer is firmware that fails in the
# field, so conversions are errors here rather than noise.
add_library(cads_flags INTERFACE)
target_compile_options(cads_flags INTERFACE
    -Wall
    -Wextra
    -Wshadow
    -Wundef
    -Wdouble-promotion
    -Wformat=2
    -Wno-unused-parameter
    $<$<CONFIG:Debug>:-Og>
    $<$<CONFIG:Debug>:-g3>
    $<$<CONFIG:Release>:-Os>
    $<$<CONFIG:Release>:-g>
    -ffunction-sections
    -fdata-sections
)

# -fstack-usage: emit one .su file per translation unit giving each function's
# stack frame size, so the worst-case MSP nesting chain (SysTick + a nested
# USART3/DMA2 frame + the fault dump) and the UI task's deepest path can be
# bounded statically from the call graph rather than guessed. Compile-time
# only: no code, no RAM, no effect on __cads_heap_size. Firmware target only -
# the host build has no fixed stack worth bounding.
if(CADS_TARGET STREQUAL "itsboard")
    target_compile_options(cads_flags INTERFACE -fstack-usage)
endif()

# Every CADS_APP_* option above becomes a CADS_APP_*_ENABLED compile
# definition on cads_flags - which essentially every target in this
# project already links (cads_apps, cads_app_menu, and each per-app
# library alike) - rather than wiring it per target. A file that reaches
# into a specific optional app (apps/menu/cads_menu_app.c, and a few of
# apps/bringup's own single-app demo commands: explorer_gui_demo.c for
# gpio, explorer_filebrowser_demo.c for filebrowser, explorer_app_demo.c
# for gpio+game) guards that reach with #ifdef on the matching macro; a
# file that does not reach for an optional app needs no guard and sees
# no difference from before this section existed.
if(CADS_APP_SETTINGS)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_SETTINGS_ENABLED)
endif()
if(CADS_APP_ABOUT)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_ABOUT_ENABLED)
endif()
if(CADS_APP_GPIO)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_GPIO_ENABLED)
endif()
if(CADS_APP_NETINFO)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_NETINFO_ENABLED)
endif()
if(CADS_APP_FILEBROWSER)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_FILEBROWSER_ENABLED)
endif()
if(CADS_APP_GAME)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_GAME_ENABLED)
endif()
if(CADS_APP_NETIPERF)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_NETIPERF_ENABLED)
endif()
if(CADS_APP_NETTOOLS)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_NETTOOLS_ENABLED)
endif()
if(CADS_APP_ACTIVE)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_ACTIVE_ENABLED)
endif()
if(CADS_APP_MARAUDER)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_MARAUDER_ENABLED)
endif()
if(CADS_APP_RNLAB)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_RNLAB_ENABLED)
endif()
if(CADS_APP_WETTER)
    target_compile_definitions(cads_flags INTERFACE CADS_APP_WETTER_ENABLED)
endif()

# --- modules -----------------------------------------------------------------
# The toolbox is target neutral: the same sources link into the firmware and
# into the host unit tests, which is the point of it sitting at the bottom of
# the dependency graph.
add_subdirectory(modules/toolbox)

# Storage is target neutral too, in the same sense: cads_storage.c and
# cads_kv.c are plain C11 against cads/storage/flash.h, and that header has
# two implementations (src/cads_flash_stm32f4.c, src/cads_flash_host.c)
# selected the same way this top-level file already picks CADS_TARGET.
add_subdirectory(modules/storage)

# Config: portable text config file over cads/storage (parse/serialize are
# host-tested; load/save wrap littlefs). See modules/config.
add_subdirectory(modules/config)

# Security: AEAD wrapper (XChaCha20-Poly1305 via vendored Monocypher) for the
# board <-> Mac link - target neutral in the same sense as storage/config,
# zero HAL dependency, fully host-testable. See modules/security.
add_subdirectory(modules/security)

# Net is target neutral in the same sense as storage: cads/net/net.h has two
# implementations (src/cads_net_board.c, a real lwIP netif over hal_eth_mac.h;
# src/cads_net_sim.c, an honest "no link" stub - see that file's own header
# for why the simulator does not pretend to have RMII hardware).
add_subdirectory(modules/net)
add_subdirectory(modules/wifi)

# netx is the active-tooling counterpart to net/net: net owns the honest lwIP
# netif, netx owns the forged-frame builders (portable, host unit-tested) and
# the raw L2 TX / promiscuous-capture surface (board/sim split). Only the M9
# suite links it; it has no other callers.
add_subdirectory(modules/netx)

# cads_cli.c (the shared command table) is portable; its TCP transport has
# the same board/host split as cads/net/net.h and for the same reason.
add_subdirectory(modules/cli)

# The crash-forensics ring buffer is fully portable (see modules/diag's own
# CMakeLists.txt) - only its callers (the board's fault handlers and panic
# path) are target specific.
add_subdirectory(modules/diag)

if(CADS_TARGET STREQUAL "itsboard")
    add_subdirectory(modules/kernel)
endif()

# --- portable layers ---------------------------------------------------------
add_library(cads_gui STATIC
    gui/canvas.c
    gui/cads_splash.c
    gui/assets/cads_logo.c
    gui/fonts/cads_fonts.c
)
target_include_directories(cads_gui PUBLIC
    ${CADS_ROOT}/gui
    ${CADS_ROOT}/gui/fonts
    ${CADS_ROOT}/core
)
target_link_libraries(cads_gui PUBLIC cads_toolbox cads_flags)

add_library(cads_services STATIC
    services/input/cads_input.c
)
target_include_directories(cads_services PUBLIC ${CADS_ROOT}/services)
target_link_libraries(cads_services PUBLIC cads_gui cads_flags)

# The task layer has two implementations: one that drives a scheduler and one
# for the host, which has none. Everything else in cads_apps is portable.
if(CADS_TARGET STREQUAL "itsboard")
    set(CADS_TASKS_SOURCE apps/bringup/tasks.c)
    set(CADS_EXPLORER_ETH_SOURCE apps/bringup/explorer_eth.c)
    set(CADS_EXPLORER_SCREENCAST_SOURCE apps/bringup/explorer_screencast_demo.c)
    set(CADS_EXPLORER_HTTP_SOURCE apps/bringup/explorer_http_demo.c)
    set(CADS_EXPLORER_IPERF_SOURCE apps/bringup/explorer_iperf_demo.c)
    set(CADS_EXPLORER_PKTGEN_SOURCE apps/bringup/explorer_pktgen_demo.c)
    set(CADS_EXPLORER_SNIFF_SOURCE apps/bringup/explorer_sniff_demo.c)
    set(CADS_EXPLORER_MACTABLE_SOURCE apps/bringup/explorer_mactable_demo.c)
    set(CADS_EXPLORER_L2DISCOVER_SOURCE apps/bringup/explorer_l2discover_demo.c)
    set(CADS_EXPLORER_DHCPWATCH_SOURCE apps/bringup/explorer_dhcpwatch_demo.c)
    set(CADS_EXPLORER_ARPWATCH_SOURCE apps/bringup/explorer_arpwatch_demo.c)
    set(CADS_EXPLORER_SSDPWATCH_SOURCE apps/bringup/explorer_ssdpwatch_demo.c)
    set(CADS_EXPLORER_TRAFFICSTATS_SOURCE apps/bringup/explorer_trafficstats_demo.c)
    set(CADS_EXPLORER_WOL_SOURCE apps/bringup/explorer_wol_demo.c)
    set(CADS_EXPLORER_FREQ_SOURCE apps/bringup/explorer_freq_demo.c)
    set(CADS_EXPLORER_PWM_SOURCE apps/bringup/explorer_pwm_demo.c)
    set(CADS_EXPLORER_LOGIC_SOURCE apps/bringup/explorer_logic_demo.c)
else()
    set(CADS_TASKS_SOURCE apps/bringup/tasks_sim.c)
    set(CADS_EXPLORER_ETH_SOURCE apps/bringup/explorer_eth_sim.c)
    set(CADS_EXPLORER_SCREENCAST_SOURCE apps/bringup/explorer_screencast_demo_sim.c)
    set(CADS_EXPLORER_HTTP_SOURCE apps/bringup/explorer_http_demo_sim.c)
    set(CADS_EXPLORER_IPERF_SOURCE apps/bringup/explorer_iperf_demo_sim.c)
    set(CADS_EXPLORER_PKTGEN_SOURCE apps/bringup/explorer_pktgen_demo_sim.c)
    set(CADS_EXPLORER_SNIFF_SOURCE apps/bringup/explorer_sniff_demo_sim.c)
    set(CADS_EXPLORER_MACTABLE_SOURCE apps/bringup/explorer_mactable_demo_sim.c)
    set(CADS_EXPLORER_L2DISCOVER_SOURCE apps/bringup/explorer_l2discover_demo_sim.c)
    set(CADS_EXPLORER_DHCPWATCH_SOURCE apps/bringup/explorer_dhcpwatch_demo_sim.c)
    set(CADS_EXPLORER_ARPWATCH_SOURCE apps/bringup/explorer_arpwatch_demo_sim.c)
    set(CADS_EXPLORER_SSDPWATCH_SOURCE apps/bringup/explorer_ssdpwatch_demo_sim.c)
    set(CADS_EXPLORER_TRAFFICSTATS_SOURCE apps/bringup/explorer_trafficstats_demo_sim.c)
    set(CADS_EXPLORER_WOL_SOURCE apps/bringup/explorer_wol_demo_sim.c)
    set(CADS_EXPLORER_FREQ_SOURCE apps/bringup/explorer_freq_demo_sim.c)
    set(CADS_EXPLORER_PWM_SOURCE apps/bringup/explorer_pwm_demo_sim.c)
    set(CADS_EXPLORER_LOGIC_SOURCE apps/bringup/explorer_logic_demo_sim.c)
endif()

# GUI stack: view/dispatcher/compositor, widgets, and the full M6 app tree -
# desktop, settings, about, gpio, netinfo, filebrowser and game, plus the menu
# that ties them together. apps/gpio was the first wired in (the initial
# hardware smoke test, no Ethernet dependency, directly hardware-observable);
# the rest followed once that stack was proven on real silicon. See
# docs/ROADMAP.md M3/M6.
#
# Every app past desktop is gated by its own CADS_APP_* option (see this
# file's own "optional apps" section above) - a library that is never
# add_subdirectory()'d here never gets built at all, not just excluded
# from the final link.
add_subdirectory(gui/view)
add_subdirectory(gui/widgets)
add_subdirectory(apps/desktop)
if(CADS_APP_SETTINGS)
    add_subdirectory(apps/settings)
endif()
if(CADS_APP_ABOUT)
    add_subdirectory(apps/about)
endif()
if(CADS_APP_NETINFO)
    add_subdirectory(apps/netinfo)
endif()
if(CADS_APP_GPIO)
    add_subdirectory(apps/gpio)
endif()
if(CADS_APP_FILEBROWSER)
    add_subdirectory(apps/filebrowser)
endif()
if(CADS_APP_GAME)
    add_subdirectory(apps/game)
endif()
if(CADS_APP_NETIPERF)
    add_subdirectory(apps/netiperf)
endif()
if(CADS_APP_NETTOOLS)
    add_subdirectory(apps/nettools)
endif()
if(CADS_APP_ACTIVE)
    add_subdirectory(apps/active)
endif()
if(CADS_APP_MARAUDER)
    add_subdirectory(apps/marauder)
endif()
if(CADS_APP_RNLAB)
    add_subdirectory(apps/rnlab)
endif()
if(CADS_APP_WETTER)
    add_subdirectory(apps/wetter)
endif()
add_subdirectory(apps/menu)

add_library(cads_apps STATIC
    apps/bringup/bringup.c
    apps/bringup/input_probe.c
    apps/bringup/explorer.c
    apps/bringup/explorer_capture_buffer.c
    apps/bringup/explorer_gui_demo.c
    apps/bringup/explorer_app_demo.c
    apps/bringup/explorer_storage_test.c
    apps/bringup/explorer_filebrowser_demo.c
    apps/bringup/explorer_cli_demo.c
    apps/bringup/explorer_arp_demo.c
    apps/bringup/explorer_ping_demo.c
    apps/bringup/explorer_traceroute_demo.c
    apps/bringup/explorer_continuity_demo.c
    apps/bringup/explorer_throughput_demo.c
    ${CADS_TASKS_SOURCE}
    ${CADS_EXPLORER_ETH_SOURCE}
    ${CADS_EXPLORER_SCREENCAST_SOURCE}
    ${CADS_EXPLORER_HTTP_SOURCE}
    ${CADS_EXPLORER_IPERF_SOURCE}
    ${CADS_EXPLORER_PKTGEN_SOURCE}
    ${CADS_EXPLORER_SNIFF_SOURCE}
    ${CADS_EXPLORER_MACTABLE_SOURCE}
    ${CADS_EXPLORER_L2DISCOVER_SOURCE}
    ${CADS_EXPLORER_DHCPWATCH_SOURCE}
    ${CADS_EXPLORER_ARPWATCH_SOURCE}
    ${CADS_EXPLORER_SSDPWATCH_SOURCE}
    ${CADS_EXPLORER_TRAFFICSTATS_SOURCE}
    ${CADS_EXPLORER_WOL_SOURCE}
    ${CADS_EXPLORER_FREQ_SOURCE}
    ${CADS_EXPLORER_PWM_SOURCE}
    ${CADS_EXPLORER_LOGIC_SOURCE}
)
if(CADS_TARGET STREQUAL "itsboard")
    target_sources(cads_apps PRIVATE apps/bringup/explorer_kernel_test.c)
    target_sources(cads_apps PRIVATE apps/bringup/explorer_fault_test.c)
else()
    target_sources(cads_apps PRIVATE apps/bringup/explorer_kernel_test_sim.c)
    target_sources(cads_apps PRIVATE apps/bringup/explorer_fault_test_sim.c)
endif()
target_link_libraries(cads_apps PUBLIC cads_app_desktop cads_app_menu)
# cads_apps needs its own direct link against these three specifically (not
# just transitively through cads_app_menu, which links them PRIVATE and so
# does not re-export them) because explorer_gui_demo.c/
# explorer_filebrowser_demo.c/explorer_app_demo.c call straight into
# apps/gpio, apps/filebrowser and apps/game themselves - see those files'
# own CADS_APP_*_ENABLED guards for why each is conditional here too.
if(CADS_APP_GPIO)
    target_link_libraries(cads_apps PUBLIC cads_app_gpio)
endif()
if(CADS_APP_FILEBROWSER)
    target_link_libraries(cads_apps PUBLIC cads_app_filebrowser)
endif()
if(CADS_APP_GAME)
    target_link_libraries(cads_apps PUBLIC cads_app_game)
endif()
if(CADS_APP_NETTOOLS)
    target_link_libraries(cads_apps PUBLIC cads_app_nettools)
endif()
if(CADS_APP_NETINFO)
    # explorer_app_demo.c ticks it (screen refresh, D8/D9 DHCP lamps).
    target_link_libraries(cads_apps PUBLIC cads_app_netinfo)
endif()
if(CADS_APP_ACTIVE)
    target_link_libraries(cads_apps PUBLIC cads_app_active)
endif()
if(CADS_APP_MARAUDER)
    target_link_libraries(cads_apps PUBLIC cads_app_marauder)
    # The light organ follows the Marauder link state (cads_marauder.h) and
    # is only ticked under CADS_APP_MARAUDER_ENABLED - built unconditionally,
    # it broke every -DCADS_APP_MARAUDER=OFF build.
    target_sources(cads_apps PRIVATE apps/bringup/cads_lightorgan.c)
endif()
if(CADS_APP_RNLAB)
    # explorer.c/explorer_app_demo.c call rnlab_init()/rnlab_poll()/
    # rnlab_serial_*() - network up at boot and `lab` on the serial console.
    target_link_libraries(cads_apps PUBLIC cads_app_rnlab)
endif()
if(CADS_APP_WETTER)
    # explorer_app_demo.c calls cads_wetter_tick() every loop pass.
    target_link_libraries(cads_apps PUBLIC cads_app_wetter)
endif()
if(CADS_APP_SETTINGS)
    # explorer_app_demo.c calls cads_touch_calib_tick() straight into
    # apps/settings, so cads_apps needs its include path and library directly,
    # not just transitively-PRIVATE through cads_app_menu.
    target_link_libraries(cads_apps PUBLIC cads_app_settings)
endif()
target_link_libraries(cads_apps PUBLIC cads_config)
target_include_directories(cads_apps PUBLIC ${CADS_ROOT}/apps)
target_link_libraries(cads_apps PUBLIC cads_services cads_gui cads_flags cads_storage cads_net cads_wifi cads_cli cads_diag)
if(CADS_TARGET STREQUAL "itsboard")
    target_link_libraries(cads_apps PUBLIC cads_kernel)
endif()

# --- target specific ---------------------------------------------------------
if(CADS_TARGET STREQUAL "itsboard")
    add_subdirectory(targets/itsboard)
    target_link_libraries(cads_gui PUBLIC cads_hal_itsboard)
    # cads_net_board.c calls into hal_eth_mac.h/hal_eth_mdio.h/hal_spi.h, but
    # modules/net/CMakeLists.txt cannot declare that dependency itself -
    # cads_hal_itsboard is add_subdirectory'd later than modules/net (same
    # reason it lists targets/itsboard's include paths by hand instead of
    # linking the target). Declaring it here, now that the target exists,
    # lets CMake's own link-line generation place cads_hal_itsboard whenever
    # (and however many times) the final executable actually needs it,
    # instead of trusting a fixed position in the hand-written link list.
    target_link_libraries(cads_net PUBLIC cads_hal_itsboard)
    if(CADS_APP_RNLAB)
        if(CADS_RNLAB_ETH_RX_COUNT LESS 4 OR CADS_RNLAB_ETH_RX_COUNT GREATER 32)
            message(FATAL_ERROR "CADS_RNLAB_ETH_RX_COUNT must be 4..32, got ${CADS_RNLAB_ETH_RX_COUNT}")
        endif()
        # The driver sizes its ring from it; cads_net_board.c its per-poll
        # drain budget.
        target_compile_definitions(cads_hal_itsboard PRIVATE CADS_RNLAB_ETH_RX_COUNT=${CADS_RNLAB_ETH_RX_COUNT})
        target_compile_definitions(cads_net PRIVATE CADS_RNLAB_ETH_RX_COUNT=${CADS_RNLAB_ETH_RX_COUNT})

        # Not every combination of the four lab options fits the 192 KB of
        # SRAM (framebuffer and display stage take 90 KB of it, each RX
        # descriptor 1552 B, and a big TCP window moves lwIP's PBUF_POOL
        # there). The linker is the exact check, but it only speaks up after
        # the whole build and only says ".dmaram will not fit in region RAM".
        # This estimate rejects such a combination at configure time and
        # names the deepest RX ring that fits. It mirrors lwipopts.h (where
        # the pools go) and l09_congestion_control.c (where the trace ring
        # goes); the base is measured: SRAM of a default build minus its RX
        # ring. scripts/build_lab_variants.sh compares the estimate with the
        # linker's figure for every variant, so a stale mirror is noticed.
        set(_sram_total 196608)
        set(_sram_base 112096)
        set(_sram_per_rx 1552)
        math(EXPR _mem_size "${CADS_RNLAB_TCP_SND_BUF_MSS} * ${CADS_RNLAB_TCP_MSS} + 2048")
        if(_mem_size LESS 4096)
            set(_mem_size 4096)
        endif()
        set(_pool_bufs 10)
        if(CADS_RNLAB_TCP_WND_MSS GREATER 8)
            math(EXPR _pool_bufs "${CADS_RNLAB_TCP_WND_MSS} + 1")
        endif()
        set(_ccm_share 28672)
        if(CADS_RNLAB_TCP_MSS GREATER 536)
            set(_ccm_share 36864)
        endif()
        math(EXPR _ccm_need "${_pool_bufs} * (${CADS_RNLAB_TCP_MSS} + 80) + 4096 + ${_mem_size}")
        set(_sram_lwip 0)
        if(_ccm_need GREATER _ccm_share)
            # PBUF_POOL (TCP_MSS + 72 B each) and TCP_SEG (20 B each) in SRAM.
            math(EXPR _sram_lwip "${_pool_bufs} * (${CADS_RNLAB_TCP_MSS} + 72) + 80 * ${CADS_RNLAB_TCP_SND_BUF_MSS} + 8")
        elseif(CADS_RNLAB_TCP_MSS GREATER 536)
            set(_sram_lwip 7680) # L09's trace ring
        endif()
        math(EXPR CADS_RNLAB_SRAM_ESTIMATE "${_sram_base} + ${_sram_lwip} + ${CADS_RNLAB_ETH_RX_COUNT} * ${_sram_per_rx}")
        math(EXPR _rx_max "(${_sram_total} - ${_sram_base} - ${_sram_lwip}) / ${_sram_per_rx}")
        message(STATUS "apps/rnlab: SRAM estimate ${CADS_RNLAB_SRAM_ESTIMATE} B of ${_sram_total} B "
                       "(TCP_MSS ${CADS_RNLAB_TCP_MSS}, WND ${CADS_RNLAB_TCP_WND_MSS}, "
                       "SND_BUF ${CADS_RNLAB_TCP_SND_BUF_MSS}, RX ${CADS_RNLAB_ETH_RX_COUNT})")
        if(CADS_RNLAB_SRAM_ESTIMATE GREATER _sram_total)
            message(FATAL_ERROR
                "This lab configuration does not fit the board's SRAM: "
                "TCP_MSS ${CADS_RNLAB_TCP_MSS} / TCP_WND_MSS ${CADS_RNLAB_TCP_WND_MSS} / "
                "TCP_SND_BUF_MSS ${CADS_RNLAB_TCP_SND_BUF_MSS} with ETH_RX_COUNT ${CADS_RNLAB_ETH_RX_COUNT} "
                "needs about ${CADS_RNLAB_SRAM_ESTIMATE} B of ${_sram_total} B.\n"
                "With this TCP window the RX ring can be at most "
                "-DCADS_RNLAB_ETH_RX_COUNT=${_rx_max} (or choose a smaller CADS_RNLAB_TCP_WND_MSS). "
                "See apps/rnlab/README.md, section \"TCP-Parameter\".")
        endif()
    endif()

    set(CADS_LINKER_SCRIPT ${CADS_ROOT}/targets/itsboard/linker/cads_itsboard.ld)

    add_executable(cads-zero.elf targets/itsboard/main.c)
    target_link_libraries(cads-zero.elf PRIVATE cads_apps cads_services cads_gui cads_kernel cads_hal_itsboard cads_diag cads_flags)
    target_link_options(cads-zero.elf PRIVATE
        -T${CADS_LINKER_SCRIPT}
        -Wl,--gc-sections
        -Wl,-Map=${CMAKE_BINARY_DIR}/cads-zero.map
        -Wl,--print-memory-usage
        -Wl,--no-warn-rwx-segments
        -nostartfiles
    )
    set_target_properties(cads-zero.elf PROPERTIES LINK_DEPENDS ${CADS_LINKER_SCRIPT})
    if(CADS_APP_RNLAB)
        # praktikum/start only (CTO decision 2026-09-28): the linker script's
        # 48K SRAM "heap" floor has no run-time consumer - no malloc/_sbrk is
        # linked, lwIP uses static pools, the main stack lives in CCM - so the
        # lab build drops it to 0 and may spend that SRAM on lwIP pools for
        # the big TCP windows (modules/net/include/lwipopts.h). The CI margin
        # gate (scripts/check_ram_budget.py, reads this same symbol) remains.
        target_link_options(cads-zero.elf PRIVATE -Wl,--defsym=__cads_heap_floor=0)
    endif()

    add_custom_command(TARGET cads-zero.elf POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:cads-zero.elf> ${CMAKE_BINARY_DIR}/cads-zero.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex   $<TARGET_FILE:cads-zero.elf> ${CMAKE_BINARY_DIR}/cads-zero.hex
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:cads-zero.elf>
        COMMENT "Producing cads-zero.bin / .hex and reporting size"
    )

    # A real, buildable CMake target - not a script only reachable through a
    # separate task menu. This is what lets CMake Tools' own status bar/kit
    # picker/target sidebar drive flashing directly (build this target the
    # same way you'd build any other), rather than flashing only being
    # reachable through VS Code's Command Palette or a custom task - see
    # docs/how-to/vscode-setup.md's own note on why that distinction matters.
    # Delegates to scripts/flash.sh itself rather than reimplementing its
    # SAFETY.md-documented constraints (sector-erase only, no mass erase,
    # 0x08000000 only) a second time in CMake.
    add_custom_target(flash
        COMMAND ${CADS_ROOT}/scripts/flash.sh
        DEPENDS cads-zero.elf
        COMMENT "Flashing cads-zero.bin over ST-Link (scripts/flash.sh)"
        USES_TERMINAL
    )
else()
    add_subdirectory(targets/sim)

    # Host FS tool: get/put files inside a littlefs image dumped off the board,
    # using the same cads/storage + littlefs code the firmware runs (so the
    # on-disk format always matches). Backs scripts/cads_config.py.
    add_executable(cads_fs tools/cads_fs.c)
    target_link_libraries(cads_fs PRIVATE cads_storage)

    enable_testing()
    add_subdirectory(tests)
    # Needs cads-zero-sim to exist, and needs enable_testing() to have already
    # run in this directory scope for its add_test() calls to register with
    # ctest - both of which is why this is added from here rather than from
    # inside targets/sim/CMakeLists.txt itself, which runs before either.
    add_subdirectory(targets/sim/tests)
endif()
