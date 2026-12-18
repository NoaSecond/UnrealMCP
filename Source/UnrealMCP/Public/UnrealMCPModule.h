// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/IConsoleManager.h"
#include "Modules/ModuleManager.h"

class FUnrealMCPServer;

DECLARE_LOG_CATEGORY_EXTERN(LogUnrealMCP, Log, All);

class FUnrealMCPModule : public IModuleInterface
{
public:
	//~ Begin IModuleInterface
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;
	//~ End IModuleInterface

	bool StartServer();
	void StopServer();

private:
	void RegisterConsoleCommands();
	void UnregisterConsoleCommands();

	TUniquePtr<FUnrealMCPServer> McpServer;
	TArray<IConsoleObject*> ConsoleCommands;
};
