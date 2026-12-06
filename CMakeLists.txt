cmake_minimum_required(VERSION 3.22)
project(qshot VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets DBus Svg Test)

add_library(qshot_core STATIC
    src/AppConfig.h
    src/AppConfig.cpp
    src/ScreenCapturer.h
    src/ScreenCapturer.cpp
    src/AnnotationModel.h
    src/AnnotationModel.cpp
    src/CaptureOverlay.h
    src/CaptureOverlay.cpp
    src/PinWindow.h
    src/PinWindow.cpp
    src/SettingsDialog.h
    src/SettingsDialog.cpp
    src/QShotDaemon.h
    src/QShotDaemon.cpp
    src/HardwareProbe.h
    src/HardwareProbe.cpp
    src/ScreenRecorder.h
    src/ScreenRecorder.cpp
    src/RecordWidgets.h
    src/RecordWidgets.cpp
    resources.qrc
)

target_include_directories(qshot_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(qshot_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::DBus
    Qt6::Svg
)

add_executable(qshot src/main.cpp resources.qrc)
target_link_libraries(qshot PRIVATE qshot_core)

enable_testing()
add_executable(tst_qshot tests/tst_annotations.cpp resources.qrc)
target_link_libraries(tst_qshot PRIVATE qshot_core Qt6::Test)
add_test(NAME tst_qshot COMMAND tst_qshot)
