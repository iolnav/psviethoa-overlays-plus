# CMake toolchain: build static libraries for PS5 payloads on Windows.
# Calls LLVM clang directly (the SDK .cmd wrappers break on paths with spaces).
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_VERSION 9)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_CROSSCOMPILING ON)

if(NOT DEFINED PS5_SDK)
  set(PS5_SDK "D:/ps5sdk")
endif()
if(NOT DEFINED LLVM_BIN)
  set(LLVM_BIN "C:/Program Files/LLVM/bin")
endif()

set(CMAKE_C_COMPILER   "${LLVM_BIN}/clang.exe")
set(CMAKE_CXX_COMPILER "${LLVM_BIN}/clang++.exe")
set(CMAKE_ASM_COMPILER "${LLVM_BIN}/clang.exe")
set(CMAKE_AR           "${LLVM_BIN}/llvm-ar.exe" CACHE FILEPATH "")
set(CMAKE_RANLIB       "${LLVM_BIN}/llvm-ranlib.exe" CACHE FILEPATH "")
set(CMAKE_C_COMPILER_TARGET   x86_64-sie-ps5)
set(CMAKE_CXX_COMPILER_TARGET x86_64-sie-ps5)
set(CMAKE_ASM_COMPILER_TARGET x86_64-sie-ps5)

set(_ps5_common "--no-default-config -isysroot ${PS5_SDK} -fno-stack-protector -fno-plt -femulated-tls -fPIC -march=znver2 -fvisibility-nodllstorageclass=default")
set(CMAKE_C_FLAGS_INIT   "${_ps5_common} -isystem ${PS5_SDK}/target/include")
set(CMAKE_ASM_FLAGS_INIT "${_ps5_common} -isystem ${PS5_SDK}/target/include")
# The PS5 target turns exceptions off by default; ORT needs them.
# LLVM 23 flags abseil's lifetime_capture_by(this) as deprecated; keep it a warning.
set(CMAKE_CXX_FLAGS_INIT "${_ps5_common} -stdlib++-isystem ${PS5_SDK}/target/include/c++/v1 -fexceptions -fcxx-exceptions -Wno-deprecated-attributes")

# Only static libraries are produced here; the payload is linked by build.py.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "")
set(CMAKE_POSITION_INDEPENDENT_CODE ON CACHE BOOL "")

set(CMAKE_FIND_ROOT_PATH "${PS5_SDK}/target")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
