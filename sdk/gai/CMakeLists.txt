project(gai LANGUAGES CXX)

add_library(gai SHARED
    src/gai_api.cpp
)

target_compile_definitions(gai PRIVATE GAI_BUILD)

target_include_directories(gai
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if (MSVC)
  target_compile_options(gai PRIVATE /utf-8)
endif()
