cmake_minimum_required(VERSION 3.16)

project(gai LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(GAI_SOURCES
  include/gai.h
  src/gai_api.cpp
)

add_library(gai SHARED ${GAI_SOURCES})

target_compile_definitions(gai PRIVATE GAI_BUILD_DLL)

target_include_directories(gai
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if (MSVC)
  target_compile_options(gai PRIVATE /utf-8)
endif()

set(ORT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime")
set(ORT_INCLUDE_DIR "${ORT_ROOT}/include")
set(ORT_LIB_DIR "${ORT_ROOT}/lib")
set(ORT_BIN_DIR "${ORT_ROOT}/bin")
set(ORT_LIB "${ORT_LIB_DIR}/onnxruntime.lib")

if (EXISTS "${ORT_INCLUDE_DIR}/onnxruntime_cxx_api.h" AND EXISTS "${ORT_LIB}")
  message(STATUS "gai: ONNX Runtime found at ${ORT_ROOT}")
  target_compile_definitions(gai PRIVATE GAI_ENABLE_ORT)
  target_include_directories(gai PRIVATE "${ORT_INCLUDE_DIR}")
  target_link_libraries(gai PRIVATE "${ORT_LIB}")

  if (EXISTS "${ORT_BIN_DIR}")
    file(GLOB ORT_RUNTIME_DLLS "${ORT_BIN_DIR}/*.dll")
    foreach(_dll ${ORT_RUNTIME_DLLS})
      add_custom_command(TARGET gai POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${_dll}"
          $<TARGET_FILE_DIR:gai>)
    endforeach()
  endif()
else()
  message(WARNING "gai: ONNX Runtime package not found under ${ORT_ROOT}. Building stub-only AI DLL.")
endif()

# The top-level project enables AUTOMOC/AUTOUIC/AUTORCC for Qt apps; gai does
# not use Qt, so turn them off for this target.
set_target_properties(gai PROPERTIES
  OUTPUT_NAME "gai"
  AUTOMOC OFF
  AUTOUIC OFF
  AUTORCC OFF
)
