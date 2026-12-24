find_path(CR_INCLUDE_DIRS "cr.h")

file(GLOB_RECURSE SRC_FILES
        CONFIGURE_DEPENDS
        Src/*.cpp
        Src/*.c
        Src/*.hpp
        Src/*.h
)

add_library(StealthHUD SHARED ${SRC_FILES})

set_target_properties(StealthHUD PROPERTIES PREFIX "" OUTPUT_NAME StealthHUD)

target_include_directories(StealthHUD PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Src
        ${CR_INCLUDE_DIRS}
)

target_link_libraries(StealthHUD PRIVATE ZKntSdkInterface imgui::imgui)
