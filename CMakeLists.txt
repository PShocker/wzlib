cmake_minimum_required(VERSION 3.17)
project(wzlibcpp)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        # 去掉调试符号
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -s")
        # 启用lto -flto=auto
        # 对本机cpu生成特定优化代码,可能存在兼容性问题
        # set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=native")
        # 开启后可能会闪退
        # set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -flto=auto")
    endif()
endif()

# zlibstatic 是 STATIC 目标, CMake 默认不会给它加 -fPIC (POSITION_INDEPENDENT_CODE
# 只对 SHARED/MODULE 默认为 ON)。下面 wzlib 是 SHARED 并且用 $<TARGET_OBJECTS:zlibstatic>
# 把它的 .o 直接塞进共享库, 所以在 ELF 平台 (Linux/Android) 上必须显式打开 PIC, 否则链接会报
# relocation R_X86_64_32S ... can not be used when making a shared object; recompile with -fPIC
# 在 MinGW/MSVC 上该项为空操作, 对现有 Windows 构建无影响。
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_subdirectory(zlib)

include_directories("${CMAKE_CURRENT_SOURCE_DIR}/zlib")
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/include/wz")
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/AES")

include_directories("C:/SDL3-3.4.10/include")
link_directories("C:/SDL3-3.4.10/lib/x64")

file(GLOB SOURCE_FILES src/*.cpp)
file(GLOB AES_SOURCE_FILES AES/AES.cpp)

add_library(wzlib SHARED
    ${SOURCE_FILES} 
    ${AES_SOURCE_FILES}
    $<TARGET_OBJECTS:zlibstatic>  # 直接使用 zlibstatic 的对象文件
)

target_link_libraries(wzlib PRIVATE
    SDL3  
)

if(WIN32)
        project(wzlibtest)

        add_executable(wzlibtest main/main.cpp ${SOURCE_FILES})
        target_link_libraries(wzlibtest PRIVATE SDL3)

        target_link_libraries(
                wzlibtest
                PRIVATE
                wzlib
        )
endif()