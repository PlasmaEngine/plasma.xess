#include <XeSSPlugin/XeSSPluginPCH.h>

#include <Foundation/Strings/StringConversion.h>
#include <RendererCore/Upscaling/Upscaler.h>
#include <RendererFoundation/CommandEncoder/CommandEncoder.h>
#include <RendererFoundation/Device/Device.h>
#include <RendererFoundation/Device/NativeHooksVulkan.h>
#include <XeSSPlugin/XeSSVulkan.h>

// Only the types are needed: Vulkan functions are fetched through the device's vkGetDeviceProcAddr.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <xess/xess_vk.h>

namespace plXeSSRuntime
{
  plStringBuilder GetPluginDirectory();
}

namespace
{
  struct VulkanFunctions
  {
    decltype(&xessVKGetRequiredInstanceExtensions) m_GetInstanceExtensions = nullptr;
    decltype(&xessVKGetRequiredDeviceExtensions) m_GetDeviceExtensions = nullptr;
    decltype(&xessVKGetRequiredDeviceFeatures) m_GetDeviceFeatures = nullptr;
    decltype(&xessVKCreateContext) m_CreateContext = nullptr;
    decltype(&xessVKInit) m_Init = nullptr;
    decltype(&xessVKExecute) m_Execute = nullptr;
    decltype(&xessDestroyContext) m_DestroyContext = nullptr;
    decltype(&xessSetVelocityScale) m_SetVelocityScale = nullptr;
    decltype(&xessSetLoggingCallback) m_SetLoggingCallback = nullptr;

    bool Load(HMODULE hLibrary)
    {
      m_GetInstanceExtensions = reinterpret_cast<decltype(m_GetInstanceExtensions)>(GetProcAddress(hLibrary, "xessVKGetRequiredInstanceExtensions"));
      m_GetDeviceExtensions = reinterpret_cast<decltype(m_GetDeviceExtensions)>(GetProcAddress(hLibrary, "xessVKGetRequiredDeviceExtensions"));
      m_GetDeviceFeatures = reinterpret_cast<decltype(m_GetDeviceFeatures)>(GetProcAddress(hLibrary, "xessVKGetRequiredDeviceFeatures"));
      m_CreateContext = reinterpret_cast<decltype(m_CreateContext)>(GetProcAddress(hLibrary, "xessVKCreateContext"));
      m_Init = reinterpret_cast<decltype(m_Init)>(GetProcAddress(hLibrary, "xessVKInit"));
      m_Execute = reinterpret_cast<decltype(m_Execute)>(GetProcAddress(hLibrary, "xessVKExecute"));
      m_DestroyContext = reinterpret_cast<decltype(m_DestroyContext)>(GetProcAddress(hLibrary, "xessDestroyContext"));
      m_SetVelocityScale = reinterpret_cast<decltype(m_SetVelocityScale)>(GetProcAddress(hLibrary, "xessSetVelocityScale"));
      m_SetLoggingCallback = reinterpret_cast<decltype(m_SetLoggingCallback)>(GetProcAddress(hLibrary, "xessSetLoggingCallback"));

      return m_GetInstanceExtensions && m_GetDeviceExtensions && m_GetDeviceFeatures && m_CreateContext && m_Init && m_Execute && m_DestroyContext && m_SetVelocityScale;
    }
  };

  /// Asks for what libxess.dll needs while the engine creates its VkInstance and VkDevice. libxess.dll is loaded on the
  /// first request and stays loaded until the process ends.
  class plXeSSVulkanHook : public plGALVulkanNativeHook
  {
  public:
    virtual plStringView GetName() const override { return "XeSS"; }

    virtual void GetInstanceRequirements(plGALVulkanInstanceRequirements& inout_requirements) override
    {
      if (!Load())
        return;

      uint32_t uiCount = 0;
      const char* const* pNames = nullptr;
      uint32_t uiApiVersion = 0;
      const xess_result_t result = m_Functions.m_GetInstanceExtensions(&uiCount, &pNames, &uiApiVersion);
      if (result != XESS_RESULT_SUCCESS)
      {
        plLog::Warning("XeSS: no Vulkan instance requirements (error {}).", static_cast<plInt32>(result));
        return;
      }

      inout_requirements.m_uiMinApiVersion = uiApiVersion;
      for (uint32_t i = 0; i < uiCount; ++i)
        inout_requirements.m_Extensions.PushBack(pNames[i]);
    }

    virtual void GetDeviceRequirements(const plGALVulkanPhysicalDeviceInfo& info, plGALVulkanDeviceRequirements& inout_requirements) override
    {
      if (!Load())
        return;

      const VkInstance instance = static_cast<VkInstance>(info.m_pInstance);
      const VkPhysicalDevice physicalDevice = static_cast<VkPhysicalDevice>(info.m_pPhysicalDevice);

      uint32_t uiCount = 0;
      const char* const* pNames = nullptr;
      xess_result_t result = m_Functions.m_GetDeviceExtensions(instance, physicalDevice, &uiCount, &pNames);
      if (result != XESS_RESULT_SUCCESS)
      {
        plLog::Warning("XeSS: no Vulkan device requirements (error {}); XeSS will not run on this GPU.", static_cast<plInt32>(result));
        return;
      }

      for (uint32_t i = 0; i < uiCount; ++i)
        inout_requirements.m_Extensions.PushBack(pNames[i]);

      // XeSS sets the fields it needs in the engine's 1.2 / 1.3 structures. Structures it appends (mutable descriptor
      // type) are enabled by the engine with their extension.
      if (inout_requirements.m_pFeatures != nullptr)
      {
        void* pFeatures = inout_requirements.m_pFeatures;
        result = m_Functions.m_GetDeviceFeatures(instance, physicalDevice, &pFeatures);
        if (result != XESS_RESULT_SUCCESS)
          plLog::Warning("XeSS: Vulkan device features could not be queried (error {}).", static_cast<plInt32>(result));
      }
    }

  private:
    bool Load()
    {
      if (m_hLibrary != nullptr)
        return true;
      if (m_bLoadFailed)
        return false;

      plStringBuilder sPath = plXeSSRuntime::GetPluginDirectory();
      sPath.AppendPath("libxess.dll");
      sPath.MakePathSeparatorsNative();
      m_hLibrary = LoadLibraryExW(plStringWChar(sPath), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
      if (m_hLibrary == nullptr || !m_Functions.Load(m_hLibrary))
      {
        plLog::Warning("XeSS: libxess.dll could not be loaded from '{}'; Vulkan requirements are left to the vendor extension list.", sPath);
        m_hLibrary = nullptr;
        m_bLoadFailed = true;
        return false;
      }
      return true;
    }

    HMODULE m_hLibrary = nullptr;
    bool m_bLoadFailed = false;
    VulkanFunctions m_Functions;
  };

  plXeSSVulkanHook s_Hook;

  /// Fills the XeSS view description of one array slice of a texture. Returns false for an invalid handle.
  bool GetImage(plGALDevice& ref_device, plGALTextureHandle hTexture, plUInt32 uiArraySlice, xess_vk_image_view_info& out_info, VkImageLayout& out_shaderReadLayout)
  {
    out_info = {};
    out_shaderReadLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    if (hTexture.IsInvalidated())
      return false;

    plGALNativeTexture texture;
    plGALNativeTextureDetails details;
    if (ref_device.GetNativeTexture(hTexture, texture).Failed())
      return false;

    const plUInt32 uiSlice = plMath::Min(uiArraySlice, texture.m_uiArraySize - 1);
    if (ref_device.GetNativeTextureDetails(hTexture, uiSlice, details).Failed())
      return false;

    out_info.imageView = static_cast<VkImageView>(details.m_pView);
    out_info.image = static_cast<VkImage>(texture.m_pResource);
    out_info.subresourceRange.aspectMask = details.m_uiAspectMask;
    out_info.subresourceRange.baseMipLevel = 0;
    out_info.subresourceRange.levelCount = 1;
    out_info.subresourceRange.baseArrayLayer = uiSlice;
    out_info.subresourceRange.layerCount = 1;
    out_info.format = static_cast<VkFormat>(texture.m_uiNativeFormat);
    out_info.width = texture.m_uiWidth;
    out_info.height = texture.m_uiHeight;
    out_shaderReadLayout = static_cast<VkImageLayout>(details.m_uiShaderReadLayout);
    return true;
  }

  class plXeSSVulkanUpscalerContext : public plUpscalerContext
  {
  public:
    plXeSSVulkanUpscalerContext(plGALDevice& ref_device, const VulkanFunctions& functions, const plUpscalerContextDesc& desc)
      : m_Device(ref_device)
      , m_Functions(functions)
    {
      m_Desc = desc;
    }

    ~plXeSSVulkanUpscalerContext()
    {
      if (m_hContext != nullptr)
        m_Functions.m_DestroyContext(m_hContext);
    }

    bool Create()
    {
      const plGALNativeDevice native = m_Device.GetNativeDevice();
      const VkDevice device = static_cast<VkDevice>(native.m_pDevice);

      auto pfnGetDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(native.m_pfnGetDeviceProcAddr);
      if (pfnGetDeviceProcAddr == nullptr)
        return false;
      m_pfnCmdPipelineBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(pfnGetDeviceProcAddr(device, "vkCmdPipelineBarrier"));
      if (m_pfnCmdPipelineBarrier == nullptr)
        return false;

      if (m_Functions.m_CreateContext(static_cast<VkInstance>(native.m_pInstance), static_cast<VkPhysicalDevice>(native.m_pAdapter), device, &m_hContext) != XESS_RESULT_SUCCESS)
      {
        m_hContext = nullptr;
        return false;
      }

      // XeSS explains rejected arguments only through its log.
      if (m_Functions.m_SetLoggingCallback != nullptr)
        m_Functions.m_SetLoggingCallback(m_hContext, XESS_LOGGING_LEVEL_WARNING, &plXeSS::Log);

      xess_vk_init_params_t init = {};
      init.outputResolution = {m_Desc.m_uiDisplayWidth, m_Desc.m_uiDisplayHeight};
      init.qualitySetting = plXeSS::SelectQuality(m_Desc);
      init.initFlags = plXeSS::GetInitFlags(m_Desc);

      const xess_result_t result = m_Functions.m_Init(m_hContext, &init);
      if (result != XESS_RESULT_SUCCESS)
      {
        plLog::Error("XeSS: Vulkan initialization failed (error {}).", static_cast<plInt32>(result));
        return false;
      }
      return true;
    }

    virtual plResult Execute(plGALCommandEncoder& ref_encoder, const plUpscalerExecuteParams& params) override
    {
      // The engine's velocity is current minus previous in UV units; XeSS wants the pixel offset to the previous position.
      m_Functions.m_SetVelocityScale(m_hContext, -static_cast<float>(params.m_uiRenderWidth), -static_cast<float>(params.m_uiRenderHeight));

      xess_vk_execute_params_t exec = {};
      VkImageLayout colorLayout, velocityLayout, depthLayout, maskLayout, outputLayout;
      const bool bColor = GetImage(m_Device, params.m_hColor, params.m_uiArraySlice, exec.colorTexture, colorLayout);
      const bool bVelocity = GetImage(m_Device, params.m_hVelocity, params.m_uiArraySlice, exec.velocityTexture, velocityLayout);
      const bool bDepth = GetImage(m_Device, params.m_hDepth, params.m_uiArraySlice, exec.depthTexture, depthLayout);
      GetImage(m_Device, params.m_hReactiveMask, params.m_uiArraySlice, exec.responsivePixelMaskTexture, maskLayout);
      const bool bOutput = GetImage(m_Device, params.m_hOutput, 0, exec.outputTexture, outputLayout);
      exec.jitterOffsetX = params.m_vJitterPixels.x;
      exec.jitterOffsetY = params.m_vJitterPixels.y;
      exec.exposureScale = 1.0f;
      exec.resetHistory = params.m_bReset ? 1u : 0u;
      exec.inputWidth = params.m_uiRenderWidth;
      exec.inputHeight = params.m_uiRenderHeight;

      if (!bColor || !bVelocity || !bOutput)
      {
        if (m_LastError != XESS_RESULT_ERROR_INVALID_ARGUMENT)
          plLog::Error("XeSS: missing input (color {}, velocity {}, output {}).", bColor, bVelocity, bOutput);
        m_LastError = XESS_RESULT_ERROR_INVALID_ARGUMENT;
        return PL_FAILURE;
      }

      VkCommandBuffer commandBuffer = static_cast<VkCommandBuffer>(m_Device.BeginNativeCommands(ref_encoder));
      if (commandBuffer == VK_NULL_HANDLE)
        return PL_FAILURE;

      // XeSS reads its inputs in SHADER_READ_ONLY_OPTIMAL; the render graph keeps depth in DEPTH_STENCIL_READ_ONLY_OPTIMAL.
      const bool bDepthTransition = bDepth && depthLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      if (bDepthTransition)
        TransitionDepth(commandBuffer, exec.depthTexture, depthLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

      const xess_result_t result = m_Functions.m_Execute(m_hContext, commandBuffer, &exec);

      if (bDepthTransition)
        TransitionDepth(commandBuffer, exec.depthTexture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depthLayout);

      m_Device.EndNativeCommands(ref_encoder);
      if (result != XESS_RESULT_SUCCESS && result != m_LastError)
        plLog::Error("XeSS: Vulkan execute failed (error {}).", static_cast<plInt32>(result));
      m_LastError = result;
      return result == XESS_RESULT_SUCCESS ? PL_SUCCESS : PL_FAILURE;
    }

  private:
    void TransitionDepth(VkCommandBuffer commandBuffer, const xess_vk_image_view_info& image, VkImageLayout oldLayout, VkImageLayout newLayout)
    {
      VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      barrier.srcAccessMask = 0;
      barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      barrier.oldLayout = oldLayout;
      barrier.newLayout = newLayout;
      barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      barrier.image = image.image;
      barrier.subresourceRange = image.subresourceRange;
      m_pfnCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    plGALDevice& m_Device;
    VulkanFunctions m_Functions;
    PFN_vkCmdPipelineBarrier m_pfnCmdPipelineBarrier = nullptr;
    xess_context_handle_t m_hContext = nullptr;
    xess_result_t m_LastError = XESS_RESULT_SUCCESS;
  };
} // namespace

bool plXeSSVulkan::IsDeviceReady(HMODULE hLibrary)
{
  const plGALVulkanDeviceInfo* pInfo = plGALVulkanNativeHooks::GetDeviceInfo();
  if (pInfo == nullptr)
    return false;

  VulkanFunctions functions;
  if (!functions.Load(hLibrary))
    return false;

  static bool s_bReported = false;
  plStringBuilder sMissing;

  uint32_t uiCount = 0;
  const char* const* pNames = nullptr;
  uint32_t uiApiVersion = 0;
  if (functions.m_GetInstanceExtensions(&uiCount, &pNames, &uiApiVersion) == XESS_RESULT_SUCCESS)
  {
    for (uint32_t i = 0; i < uiCount; ++i)
    {
      if (!pInfo->IsInstanceExtensionEnabled(pNames[i]))
        sMissing.AppendWithSeparator(", ", pNames[i]);
    }
    if (pInfo->m_uiInstanceApiVersion < uiApiVersion)
      sMissing.AppendWithSeparator(", ", "Vulkan instance version");
  }

  if (functions.m_GetDeviceExtensions(static_cast<VkInstance>(pInfo->m_pInstance), static_cast<VkPhysicalDevice>(pInfo->m_pPhysicalDevice), &uiCount, &pNames) != XESS_RESULT_SUCCESS)
  {
    if (!s_bReported)
      plLog::Info("XeSS: the Vulkan device does not support XeSS.");
    s_bReported = true;
    return false;
  }

  for (uint32_t i = 0; i < uiCount; ++i)
  {
    if (!pInfo->IsDeviceExtensionEnabled(pNames[i]))
      sMissing.AppendWithSeparator(", ", pNames[i]);
  }

  if (!sMissing.IsEmpty())
  {
    if (!s_bReported)
      plLog::Warning("XeSS: the Vulkan device was created without {}. Load the XeSS plugin before the renderer starts or turn Rendering.Vulkan.VendorExtensions on, then restart.", sMissing);
    s_bReported = true;
    return false;
  }
  return true;
}

plUniquePtr<plUpscalerContext> plXeSSVulkan::CreateContext(plGALDevice& ref_device, HMODULE hLibrary, const plUpscalerContextDesc& desc)
{
  VulkanFunctions functions;
  if (!functions.Load(hLibrary))
    return nullptr;

  plUniquePtr<plXeSSVulkanUpscalerContext> pContext = PL_DEFAULT_NEW(plXeSSVulkanUpscalerContext, ref_device, functions, desc);
  if (!pContext->Create())
    return nullptr;
  return pContext;
}

PL_STATICLINK_FILE(XeSSPlugin, XeSSPlugin_XeSSVulkan);
