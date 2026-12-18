// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class UnrealMCP : ModuleRules
{
	public UnrealMCP(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(
			new[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"DeveloperSettings",
				"Json",
				"JsonUtilities",
				"HTTPServer",
			}
		);

		PrivateDependencyModuleNames.AddRange(
			new[]
			{
				"UnrealEd",
				"LevelEditor",
				"AssetRegistry",
				"BlueprintGraph",
				"Kismet",
				"KismetCompiler",
				"GraphEditor",
				"MaterialEditor",
				"Slate",
				"SlateCore",
				"HTTP",
				"WebSockets",
				"Projects",
				"EditorScriptingUtilities",
				"PythonScriptPlugin",
				"UMG",
				"UMGEditor",
			}
		);
	}
}
