cmake_minimum_required(VERSION 3.25)

project(NimboServer
    VERSION 0.1.0
    DESCRIPTION "Servidor dedicado headless da NimboEngine"
    LANGUAGES CXX)

option(NIMBO_SERVER_BUILD_TESTS "Compila e registra os testes automatizados do NimboServer." ON)

# Localiza o pacote NimboEngine (build-tree do repositório irmão ou SDK instalado).
if(NOT TARGET Nimbo::Engine)
    if(NOT NimboEngine_DIR)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../NimboEngine/build/NimboEngineConfig.cmake")
            set(NimboEngine_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../NimboEngine/build" CACHE PATH "Diretório do pacote NimboEngine")
        elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../NimboEngine/install/lib/cmake/NimboEngine/NimboEngineConfig.cmake")
            set(NimboEngine_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../NimboEngine/install/lib/cmake/NimboEngine" CACHE PATH "Diretório do pacote NimboEngine")
        endif()
    endif()
    find_package(NimboEngine REQUIRED CONFIG)
endif()

add_library(NimboServerLib STATIC
    src/DedicatedServer.cpp)

target_include_directories(NimboServerLib
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src")

target_link_libraries(NimboServerLib
    PUBLIC
        Nimbo::Engine)

target_compile_features(NimboServerLib PUBLIC cxx_std_20)

add_executable(NimboServer
    src/main.cpp)

target_link_libraries(NimboServer
    PRIVATE
        NimboServerLib
        Nimbo::Engine)

target_compile_features(NimboServer PRIVATE cxx_std_20)

# Copia a DLL/SO e dependências de runtime da NimboEngine para o diretório de saída.
nimbo_copy_engine_runtime(NimboServer)

if(NIMBO_SERVER_BUILD_TESTS)
    include(CTest)
    enable_testing()

    add_executable(NimboServerTests
        tests/DedicatedServerTests.cpp)

    target_link_libraries(NimboServerTests
        PRIVATE
            NimboServerLib
            Nimbo::Engine)

    target_compile_features(NimboServerTests PRIVATE cxx_std_20)
    nimbo_copy_engine_runtime(NimboServerTests)

    add_test(NAME NimboServerTests COMMAND NimboServerTests)
    set_tests_properties(NimboServerTests PROPERTIES
        LABELS "Server;Networking"
        PASS_REGULAR_EXPRESSION "NimboServerTests: OK")
endif()
