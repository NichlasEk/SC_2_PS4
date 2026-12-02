cmake_minimum_required(VERSION 3.20)
project(StarCraftBroodWarEutherPort LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(ORBIS_PROVISIONER_BUILD_TESTS OFF CACHE BOOL "")
set(ORBIS_PROVISIONER_BUILD_HARNESS OFF CACHE BOOL "")

add_subdirectory("${EUTHERPORT_ROOT}" provisioner EXCLUDE_FROM_ALL)

add_executable(starcraft_installer
    main.cpp
    game_package.cpp
    "${EUTHERPORT_ROOT}/worms/mdns.cpp"
)
target_include_directories(starcraft_installer PRIVATE
    "${EUTHERPORT_ROOT}/src"
    "${EUTHERPORT_ROOT}/worms"
)
target_compile_options(starcraft_installer PRIVATE -maes -msse4.1)
target_link_libraries(starcraft_installer PRIVATE OrbisRecompProvisioner)

if(ORBIS)
    target_link_libraries(starcraft_installer PRIVATE SceSystemService --gc-sections)
    orbis_add_eboot(starcraft_installer "${CMAKE_BINARY_DIR}/app")
endif()
