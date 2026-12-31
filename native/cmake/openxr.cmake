# OpenXR's loader and headers for the VR screen (FPVDROID_QUEST), from Khronos's source as it was released: 1.1.67.
# Fetched when the build is configured, by its commit. Linked in, so that the APK gets no library more.
include(FetchContent)
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
set(BUILD_WITH_SYSTEM_JSONCPP OFF CACHE BOOL "" FORCE)
FetchContent_Declare(openxr
  GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
  GIT_TAG 955db1688a7e783c24a3a6bf48f9ebef203715b9)
FetchContent_MakeAvailable(openxr)
