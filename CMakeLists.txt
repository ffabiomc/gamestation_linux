cmake_minimum_required(VERSION 3.20)
project(GameStation VERSION 0.3.1 LANGUAGES CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.8)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2>=2.0.14)

pkg_check_modules(CATALOG REQUIRED IMPORTED_TARGET libcurl>=7.85 libarchive json-glib-1.0)

add_executable(gamestation src/main.cpp src/catalog.cpp src/emulator.cpp src/playback.cpp)
target_compile_features(gamestation PRIVATE cxx_std_17)
target_compile_options(gamestation PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(gamestation PRIVATE PkgConfig::GTK4 PkgConfig::SDL2 PkgConfig::CATALOG)
include(FetchContent)
FetchContent_Declare(snes9x
    GIT_REPOSITORY https://github.com/snes9xgit/snes9x.git
    GIT_TAG 921f9f7b83660eb44ad263022a57a4a029057c37
    GIT_SUBMODULES ""
)
FetchContent_MakeAvailable(snes9x)
find_program(GNU_MAKE NAMES gmake make REQUIRED)
set(SNES_CORE ${CMAKE_CURRENT_BINARY_DIR}/snes9x_libretro.so)
add_custom_command(OUTPUT "${SNES_CORE}"
    COMMAND "${GNU_MAKE}" -C "${snes9x_SOURCE_DIR}/libretro" -j2 platform=unix
    COMMAND "${CMAKE_COMMAND}" -E copy "${snes9x_SOURCE_DIR}/libretro/snes9x_libretro.so" "${SNES_CORE}"
    VERBATIM
)
add_custom_target(snes_core DEPENDS "${SNES_CORE}")
add_dependencies(gamestation snes_core)
target_include_directories(gamestation PRIVATE "${snes9x_SOURCE_DIR}/libretro")
install(FILES "${SNES_CORE}" DESTINATION lib/gamestation)
install(FILES "${snes9x_SOURCE_DIR}/LICENSE" DESTINATION share/doc/gamestation RENAME Snes9x-LICENSE)
install(TARGETS gamestation RUNTIME DESTINATION bin)

install(FILES packaging/gamestation.desktop DESTINATION share/applications)
install(FILES packaging/gamestation.svg DESTINATION share/icons/hicolor/scalable/apps)

set(CPACK_PACKAGE_NAME gamestation)
set(CPACK_PACKAGE_VENDOR GameStation)
set(CPACK_PACKAGE_CONTACT "GameStation <https://github.com/ffabiomc/gamestation_linux/issues>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Catálogo de jogos retrô para Linux")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION games)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_GROUP Amusements/Games)
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    /usr/share/applications /usr/share/icons /usr/share/icons/hicolor
    /usr/share/icons/hicolor/scalable /usr/share/icons/hicolor/scalable/apps)
include(CPack)
