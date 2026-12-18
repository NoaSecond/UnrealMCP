// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class FJsonValue;

/**
 * Result returned by executing an MCP tool on the Unreal Game Thread.
 */
struct UNREALMCP_API FMCPToolResult
{
	bool bSuccess = false;
	TSharedPtr<FJsonObject> Payload;
	FString ErrorMessage;
};

/**
 * Registry and dispatcher for all MCP tools exposed by UnrealMCP.
 */
class UNREALMCP_API FUnrealMCPToolExecutor
{
public:
	/** Returns the MCP tool schemas for `tools/list`. */
	static TArray<TSharedPtr<FJsonValue>> GetToolDefinitions();

	/** Executes a named tool with JSON arguments. Must be called on the Game Thread. */
	static FMCPToolResult ExecuteTool(const FString& ToolName, const TSharedPtr<FJsonObject>& Arguments);

private:
	static FMCPToolResult ExecuteGetSceneHierarchy(const TSharedPtr<FJsonObject>& Args);
	static FMCPToolResult ExecuteInspectAsset(const TSharedPtr<FJsonObject>& Args);
	static FMCPToolResult ExecuteSpawnOrModifyActor(const TSharedPtr<FJsonObject>& Args);
	static FMCPToolResult ExecuteEditGraphNodes(const TSharedPtr<FJsonObject>& Args);
	static FMCPToolResult ExecuteEditWidgetTree(const TSharedPtr<FJsonObject>& Args);
	static FMCPToolResult ExecuteManageAsset(const TSharedPtr<FJsonObject>& Args);
	static FMCPToolResult ExecuteEditorCommand(const TSharedPtr<FJsonObject>& Args);
};
