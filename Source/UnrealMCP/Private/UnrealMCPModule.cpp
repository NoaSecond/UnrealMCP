// Copyright Epic Games, Inc. All Rights Reserved.

#include "UnrealMCPModule.h"

#include "UnrealMCPServer.h"
#include "UnrealMCPSettings.h"

DEFINE_LOG_CATEGORY(LogUnrealMCP);

#define LOCTEXT_NAMESPACE "FUnrealMCPModule"

void FUnrealMCPModule::StartupModule()
{
	McpServer = MakeUnique<FUnrealMCPServer>();
	RegisterConsoleCommands();

	const UUnrealMCPSettings* Settings = GetDefault<UUnrealMCPSettings>();
	if (Settings && Settings->bAutoStartServer)
	{
		StartServer();
	}
}

void FUnrealMCPModule::ShutdownModule()
{
	UnregisterConsoleCommands();
	StopServer();
	McpServer.Reset();
}

bool FUnrealMCPModule::StartServer()
{
	if (!McpServer.IsValid())
	{
		McpServer = MakeUnique<FUnrealMCPServer>();
	}

	const UUnrealMCPSettings* Settings = GetDefault<UUnrealMCPSettings>();
	const int32 Port = Settings ? Settings->ServerPort : 8765;
	return McpServer->Start(Port);
}

void FUnrealMCPModule::StopServer()
{
	if (McpServer.IsValid())
	{
		McpServer->Stop();
	}
}

void FUnrealMCPModule::RegisterConsoleCommands()
{
	ConsoleCommands.Add(IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("UnrealMCP.Start"),
		TEXT("Starts the UnrealMCP JSON-RPC server."),
		FConsoleCommandDelegate::CreateLambda([this]() { StartServer(); }),
		ECVF_Default));

	ConsoleCommands.Add(IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("UnrealMCP.Stop"),
		TEXT("Stops the UnrealMCP JSON-RPC server."),
		FConsoleCommandDelegate::CreateRaw(this, &FUnrealMCPModule::StopServer),
		ECVF_Default));

	ConsoleCommands.Add(IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("UnrealMCP.Status"),
		TEXT("Logs the current status of the UnrealMCP server."),
		FConsoleCommandDelegate::CreateLambda([this]()
		{
			const bool bRunning = McpServer.IsValid() && McpServer->IsRunning();
			const int32 Port = McpServer.IsValid() ? McpServer->GetPort() : 0;
			UE_LOG(LogUnrealMCP, Log, TEXT("UnrealMCP Status: %s (Port: %d)"),
				bRunning ? TEXT("Running") : TEXT("Stopped"), Port);
		}),
		ECVF_Default));
}

void FUnrealMCPModule::UnregisterConsoleCommands()
{
	for (IConsoleObject* Cmd : ConsoleCommands)
	{
		IConsoleManager::Get().UnregisterConsoleObject(Cmd);
	}
	ConsoleCommands.Reset();
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FUnrealMCPModule, UnrealMCP)
