cmake_minimum_required(VERSION 3.20)
project(SSJJInjector LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(SSJJPayload SHARED src/payload/Payload.cpp)
target_include_directories(SSJJPayload PRIVATE src)

add_executable(SSJJInjector WIN32
    src/app/Win32Main.cpp
    src/app/Injector.cpp
    src/app/DiskPatch.cpp
    src/app/PayloadBytes.cpp
)
target_include_directories(SSJJInjector PRIVATE src src/app)
target_link_libraries(SSJJInjector PRIVATE comctl32 advapi32 psapi shell32)
