cmake_minimum_required(VERSION 3.20)
project(snipping-tool LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

find_package(PkgConfig REQUIRED)
pkg_check_modules(DEPS REQUIRED
    gtk4
    libadwaita-1
    librsvg-2.0
    cairo
    gdk-pixbuf-2.0
    libpng
    pangocairo
)

add_executable(snipping-tool
    src/main.cpp
    src/config.cpp
    src/icons.cpp
    src/capture.cpp
    src/overlay.cpp
    src/canvas.cpp
    src/app.cpp
)

target_include_directories(snipping-tool PRIVATE
    src
    ${DEPS_INCLUDE_DIRS}
)

target_link_libraries(snipping-tool PRIVATE
    ${DEPS_LIBRARIES}
)

target_compile_options(snipping-tool PRIVATE
    ${DEPS_CFLAGS_OTHER}
    -Wall -Wextra -Wno-unused-parameter -O2
)

install(TARGETS snipping-tool RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES snipping-tool.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES assets/app-icon.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps RENAME snipping-tool.png)
install(FILES assets/Landing.svg assets/app-icon.png DESTINATION ${CMAKE_INSTALL_DATADIR}/snipping-tool/assets)
