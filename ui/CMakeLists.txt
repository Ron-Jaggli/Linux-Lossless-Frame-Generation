# Optional Qt/QML control panel for lsfg-cap. Built only when Qt6 is available.
find_package(Qt6 COMPONENTS Core Gui Qml Quick QuickControls2 QUIET)

if(NOT Qt6_FOUND)
    message(STATUS "Qt6 not found — skipping lsfg-cap-ui (control panel)")
    return()
endif()

qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(lsfg-cap-ui
    main.cpp
    backend.cpp
    backend.hpp
)

qt_add_qml_module(lsfg-cap-ui
    URI lsfgcapui
    VERSION 1.0
    QML_FILES Main.qml
)

target_link_libraries(lsfg-cap-ui PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2)

install(TARGETS lsfg-cap-ui RUNTIME DESTINATION bin)
