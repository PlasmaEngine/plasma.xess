#pragma once

#include <Foundation/Basics/Platform/Win/IncludeWindows.h>
#include <Foundation/Types/UniquePtr.h>

#include <xess/xess.h>

class plGALDevice;
class plUpscalerContext;
struct plUpscalerContextDesc;

/// \brief Shared by the D3D12 and Vulkan XeSS upscaler contexts.
namespace plXeSS
{
  /// \brief The XeSS mode whose ratio is closest to the context's display to render ratio.
  xess_quality_settings_t SelectQuality(const plUpscalerContextDesc& desc);

  /// \brief XESS_INIT_FLAG_* for the context.
  plUInt32 GetInitFlags(const plUpscalerContextDesc& desc);

  /// \brief Logging callback for xessSetLoggingCallback.
  void Log(const char* szMessage, xess_logging_level_t level);
} // namespace plXeSS

/// \brief XeSS super resolution on Vulkan. Kept in its own translation unit so the Vulkan headers stay out of the D3D12
/// code.
///
/// A plGALVulkanNativeHook asks for the instance and device extensions and features libxess.dll reports. When the plugin
/// is loaded after the device was created, the engine's vendor extension list (Rendering.Vulkan.VendorExtensions)
/// covers the same set.
namespace plXeSSVulkan
{
  /// \brief Whether the current Vulkan device has every extension libxess.dll needs. Logs once what is missing.
  bool IsDeviceReady(HMODULE hLibrary);

  /// \brief A Vulkan XeSS context, or nullptr when it could not be created.
  plUniquePtr<plUpscalerContext> CreateContext(plGALDevice& ref_device, HMODULE hLibrary, const plUpscalerContextDesc& desc);
} // namespace plXeSSVulkan
