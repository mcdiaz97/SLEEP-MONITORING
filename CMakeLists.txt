cmake_minimum_required(VERSION 3.16)
project(SleepMonitor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# --- PortAudio ---------------------------------------------------------
find_package(PkgConfig REQUIRED)
pkg_check_modules(PORTAUDIO REQUIRED portaudio-2.0)

# --- FLTK ----------------------------------------------------------------
find_package(FLTK REQUIRED)

add_executable(sleep_monitor
    src/main.cpp
    src/sleep_monitor_engine.cpp
)

target_include_directories(sleep_monitor PRIVATE
    src
    ${PORTAUDIO_INCLUDE_DIRS}
    ${FLTK_INCLUDE_DIR}
)

target_link_directories(sleep_monitor PRIVATE ${PORTAUDIO_LIBRARY_DIRS})

find_package(Threads REQUIRED)

target_link_libraries(sleep_monitor PRIVATE
    ${PORTAUDIO_LIBRARIES}
    ${FLTK_LIBRARIES}
    Threads::Threads
)

target_compile_options(sleep_monitor PRIVATE ${PORTAUDIO_CFLAGS_OTHER})

install(TARGETS sleep_monitor RUNTIME DESTINATION bin)
