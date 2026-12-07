cmake_minimum_required(VERSION 3.20)
project(GameStation VERSION 0.2.0 LANGUAGES CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.8)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2>=2.0.14)

pkg_check_modules(CATALOG REQUIRED IMPORTED_TARGET libcurl>=7.85 libarchive json-glib-1.0)

add_executable(gamestation src/main.cpp src/catalog.cpp)
target_compile_features(gamestation PRIVATE cxx_std_17)
target_compile_options(gamestation PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(gamestation PRIVATE PkgConfig::GTK4 PkgConfig::SDL2 PkgConfig::CATALOG)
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
