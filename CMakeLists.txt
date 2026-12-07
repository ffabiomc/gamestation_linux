cmake_minimum_required(VERSION 3.20)
project(GameStation VERSION 0.1.0 LANGUAGES CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.8)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2>=2.0.14)

pkg_check_modules(CATALOG REQUIRED IMPORTED_TARGET libcurl>=7.85 libarchive json-glib-1.0)

add_executable(gamestation src/main.cpp src/catalog.cpp)
target_compile_features(gamestation PRIVATE cxx_std_17)
target_compile_options(gamestation PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(gamestation PRIVATE PkgConfig::GTK4 PkgConfig::SDL2 PkgConfig::CATALOG)
install(TARGETS gamestation RUNTIME DESTINATION bin)
