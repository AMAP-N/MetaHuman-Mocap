using System.IO;
using UnrealBuildTool;

public class MetaHumanMocap : ModuleRules
{
	public MetaHumanMocap(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine" });
		PrivateDependencyModuleNames.AddRange(new string[] {
			"UnrealEd", "AssetRegistry", "AssetTools", "Projects", "Json",
			"EditorScriptingUtilities", "EditorWidgets", "Slate", "SlateCore", "InputCore", "RenderCore",
			"ToolMenus", "DesktopPlatform", "ElectraBase", "ElectraSamples",
			"ElectraCodecFactory", "ElectraDecoders", "MP4Utilities", "MP4Boxes",
			"SignalProcessing"
		});
		AddEngineThirdPartyPrivateStaticDependencies(Target, "UElibPNG", "zlib");
		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicSystemLibraries.AddRange(new string[] { "mfplat.lib", "mfuuid.lib", "d3d11.lib", "d3d12.lib", "dxgi.lib" });
		}
		string MetaHumanPerf = Path.Combine(EngineDirectory, "Plugins", "MetaHuman", "MetaHumanAnimator", "Source", "MetaHumanPerformance", "MetaHumanPerformance.Build.cs");
		bool bForceNoMetaHuman = !string.IsNullOrEmpty(System.Environment.GetEnvironmentVariable("AMAP_NO_METAHUMAN"));
		if (Target.bBuildEditor && File.Exists(MetaHumanPerf) && !bForceNoMetaHuman)
		{
			PrivateDependencyModuleNames.AddRange(new string[] { "MetaHumanPerformance", "CaptureDataCore", "ImgMedia" });
			PublicDefinitions.Add("AMAP_WITH_METAHUMAN=1");
		}
		else
		{
			PublicDefinitions.Add("AMAP_WITH_METAHUMAN=0");
		}
	}
}
