// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "UnrealMCPSettings.generated.h"

/**
 * Per-user editor settings for the UnrealMCP server plugin.
 */
UCLASS(Config = EditorPerProjectUserSettings, DefaultConfig, meta = (DisplayName = "UnrealMCP"))
class UNREALMCP_API UUnrealMCPSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UUnrealMCPSettings();

	//~ Begin UDeveloperSettings Interface
	virtual FName GetCategoryName() const override;
	virtual FName GetSectionName() const override;
	//~ End UDeveloperSettings Interface

	/** HTTP port on which the local MCP JSON-RPC server listens (127.0.0.1). */
	UPROPERTY(Config, EditAnywhere, Category = "Server", meta = (ClampMin = "1024", ClampMax = "65535"))
	int32 ServerPort = 8765;

	/** Automatically start the MCP server when the Unreal Editor finishes loading the module. */
	UPROPERTY(Config, EditAnywhere, Category = "Server")
	bool bAutoStartServer = true;

	/** Allow MCP clients to execute Python scripts via IPythonScriptPlugin. */
	UPROPERTY(Config, EditAnywhere, Category = "Security")
	bool bAllowPythonExecution = true;

	/** Allow MCP clients to execute editor console commands via GEditor->Exec. */
	UPROPERTY(Config, EditAnywhere, Category = "Security")
	bool bAllowConsoleExecution = true;

	/** Maximum number of assets returned by default when indexing the Content Browser. */
	UPROPERTY(Config, EditAnywhere, Category = "Indexing", meta = (ClampMin = "1", ClampMax = "5000"))
	int32 DefaultAssetIndexLimit = 250;
};
