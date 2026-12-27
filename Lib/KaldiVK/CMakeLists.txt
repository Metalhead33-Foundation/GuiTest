add_library(KaldiVK SHARED
    ../glad/src/vulkan.c
    VkPlatform.cpp
    VkContext.cpp
    VkMemory.cpp
    VkPipelineCache.cpp
    VkCapabilities.cpp
    VkCommandExecutor.cpp
    VkExecutorFrames.cpp
    VkExecutorSwapchains.cpp
    VkExecutorResources.cpp
    VkExecutorPipelines.cpp
    VkExecutorTransfer.cpp
    VkUtil.cpp
    KaldiVulkanDevice.cpp
)
add_library(MhLib::KaldiVK ALIAS KaldiVK)
mh_configure_shared_lib(KaldiVK MH_KALDI_IMPL_EXPORT)

find_path(MHLIB_VMA_INCLUDE_DIR
    NAMES vk_mem_alloc.h
    PATH_SUFFIXES vma
    HINTS "$ENV{VULKAN_SDK}/include" /usr/local/include /usr/include
    REQUIRED
)
target_include_directories(KaldiVK PRIVATE
    "${CMAKE_SOURCE_DIR}/Lib/glad/include"
    "${MHLIB_VMA_INCLUDE_DIR}"
)
target_link_libraries(KaldiVK
    PUBLIC  MhLib::Kaldi MhLib::Euphemy MhLib::Elvavena
)

if(UNIX AND NOT APPLE AND NOT ANDROID)
    target_compile_definitions(KaldiVK PRIVATE VK_USE_PLATFORM_XLIB_KHR VK_USE_PLATFORM_WAYLAND_KHR)
elseif(WIN32)
    target_compile_definitions(KaldiVK PRIVATE VK_USE_PLATFORM_WIN32_KHR)
elseif(ANDROID)
    target_compile_definitions(KaldiVK PRIVATE VK_USE_PLATFORM_ANDROID_KHR)
endif()

mh_install_library(KaldiVK)
