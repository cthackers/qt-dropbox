cmake_minimum_required(VERSION 3.20)
project(qt_dropbox LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(GNUInstallDirs)

find_package(Qt6 QUIET COMPONENTS Core Gui Widgets Network)
if (Qt6_FOUND)
  set(QT_LIBS Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network)
else()
  find_package(Qt5 REQUIRED COMPONENTS Core Gui Widgets Network)
  set(QT_LIBS Qt5::Core Qt5::Gui Qt5::Widgets Qt5::Network)
endif()

add_executable(qt-dropbox
  main.cpp
)

target_link_libraries(qt-dropbox PRIVATE
  ${QT_LIBS}
  X11
  Xext
)

set_target_properties(qt-dropbox PROPERTIES
  AUTOMOC ON
)

configure_file(qt-dropbox.desktop.in qt-dropbox.desktop @ONLY)

install(TARGETS qt-dropbox
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/qt-dropbox.desktop
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications
)
