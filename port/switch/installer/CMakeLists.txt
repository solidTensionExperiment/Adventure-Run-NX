# port/switch/installer/CMakeLists.txt - the installer for the first time, one .nro with everything in it: the game's .nro,
# and the two files of the HOME menu icon's title (launcher/, make-title-files.py). scripts/build-switch.* runs it after the
# game's own build:
#   cmake -S port/switch/installer -B build/installer -G Ninja -DCMAKE_BUILD_TYPE=Release \
#         -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake [-DGAME_NRO=<absolute path>/BeetleAdventureRacing.nro]
cmake_minimum_required(VERSION 3.24)
project(adventure_run_nx_installer LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(SWITCH ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
get_filename_component(ROOT ${SWITCH}/../.. ABSOLUTE)
set(GAME_NRO "${ROOT}/build/switch/BeetleAdventureRacing.nro" CACHE STRING "The game's .nro, which the installer carries")
if(NOT EXISTS "${GAME_NRO}")
    message(FATAL_ERROR "GAME_NRO: build the game first and give the path of its .nro")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_program(NX_BUILD_ROMFS_EXE NAMES build_romfs HINTS "${DEVKITPRO}/tools/bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)

set(TITLE_ID 0541525F4E580000)      # also in title.h and launcher/launcher.json
file(STRINGS ${SWITCH}/platform/platform.h VERSION_LINE REGEX "kPortVersion = ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" PORT_VERSION "${VERSION_LINE}")
add_compile_options(-Wall -Wextra -ffile-prefix-map=${ROOT}/=)

# ---- The program behind the icon -------------------------------------------------------------------
add_executable(launcher launcher/launcher.c launcher/trampoline.s)
target_link_libraries(launcher PRIVATE nx)
set(TITLE ${CMAKE_CURRENT_BINARY_DIR}/title)
set(ROMFS ${CMAKE_CURRENT_BINARY_DIR}/romfs)
add_custom_command(
    OUTPUT ${ROMFS}/program.nca ${ROMFS}/control.nca
    COMMAND ${CMAKE_COMMAND} -E make_directory ${TITLE} ${ROMFS}
    COMMAND ${NX_ELF2NSO_EXE} $<TARGET_FILE:launcher> ${TITLE}/main
    COMMAND ${NX_NPDMTOOL_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/launcher/launcher.json ${TITLE}/main.npdm
    # The version is not shown for the icon: the game behind it is updated by itself.
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/make-title-files.py ${TITLE}/main ${TITLE}/main.npdm
            ${SWITCH}/icon.jpg "Adventure Run NX" "beetle-adventure-racing-recomp" "1.0.0" ${TITLE_ID} ${NX_BUILD_ROMFS_EXE} ${ROMFS}
    DEPENDS launcher launcher/launcher.json make-title-files.py ${SWITCH}/icon.jpg
    VERBATIM
)

# ---- The installer ---------------------------------------------------------------------------------
add_executable(installer main.cpp setup.cpp shader_list.cpp screens.cpp title_files.cpp title_install.cpp)
target_include_directories(installer PRIVATE ${ROOT}/lib/N64ModernRuntime/thirdparty/xxHash ${DEVKITPRO}/portlibs/switch/include)
target_link_libraries(installer PRIVATE png16 z nx)

nx_generate_nacp(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/installer.nacp
    NAME "Adventure Run NX Installer"
    AUTHOR "beetle-adventure-racing-recomp"
    VERSION "${PORT_VERSION}"
)
set(INSTALLER_NRO ${CMAKE_CURRENT_BINARY_DIR}/AdventureRunNX-Installer.nro)
add_custom_command(
    OUTPUT ${INSTALLER_NRO}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${GAME_NRO} ${ROMFS}/BeetleAdventureRacing.nro
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SWITCH}/loading_art.png ${ROMFS}/loading_art.png
    COMMAND ${NX_ELF2NRO_EXE} $<TARGET_FILE:installer> ${INSTALLER_NRO} --icon=${SWITCH}/icon.jpg
            --nacp=${CMAKE_CURRENT_BINARY_DIR}/installer.nacp --romfsdir=${ROMFS}
    DEPENDS installer ${CMAKE_CURRENT_BINARY_DIR}/installer.nacp ${ROMFS}/program.nca ${ROMFS}/control.nca
            ${GAME_NRO} ${SWITCH}/loading_art.png ${SWITCH}/icon.jpg
    VERBATIM
)
add_custom_target(installer_nro ALL DEPENDS ${INSTALLER_NRO})
