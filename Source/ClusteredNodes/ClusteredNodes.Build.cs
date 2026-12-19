using UnrealBuildTool;

public class ClusteredNodes : ModuleRules
{
	public ClusteredNodes(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"DeveloperSettings",
			"DummyHeaders",
			"FactoryGame",
			"SML"
		});
	}
}
