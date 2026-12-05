using PlasmaBuild.Core.Configuration;
using PlasmaBuild.Core.Rules;

public class XeSSPluginModule : ModuleRules
{
    public XeSSPluginModule(BuildContext context) : base(context)
    {
        PlasmaPackageSdk.ConfigurePackageModule(this, context, "Source/XeSSPlugin", "XeSSPluginPCH.h",
            "BUILDSYSTEM_BUILDING_XESSPLUGIN_LIB");

        PlasmaPackageXeSS.ConfigureConsumer(this, context);

        // The Vulkan path includes the Vulkan headers; it stays out of the D3D12 translation units.
        UnityBuildExclusions.Add("XeSSVulkan.cpp");
    }
}
