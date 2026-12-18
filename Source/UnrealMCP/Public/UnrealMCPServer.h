// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HttpResultCallback.h"
#include "HttpRouteHandle.h"
#include "HttpServerRequest.h"

class FJsonObject;
class FJsonValue;
class IHttpRouter;

/**
 * Embedded HTTP JSON-RPC 2.0 server implementing the Model Context Protocol (MCP).
 * Routes all UWorld/UAsset operations onto the Unreal Engine Game Thread.
 */
class UNREALMCP_API FUnrealMCPServer
{
public:
	FUnrealMCPServer() = default;
	~FUnrealMCPServer();

	FUnrealMCPServer(const FUnrealMCPServer&) = delete;
	FUnrealMCPServer& operator=(const FUnrealMCPServer&) = delete;

	bool Start(int32 InPort);
	void Stop();

	bool IsRunning() const { return bIsRunning; }
	int32 GetPort() const { return Port; }

private:
	bool HandleMcpRequest(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete);
	bool HandleCorsPreflight(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete);
	bool HandleHealthRequest(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete);

	void DispatchJsonRpcOnGameThread(
		const TSharedPtr<FJsonObject>& RequestObj,
		const FHttpResultCallback& OnComplete);

	TSharedPtr<FJsonObject> ProcessJsonRpcRequest(const TSharedPtr<FJsonObject>& RequestObj);

	TSharedPtr<FJsonObject> HandleInitialize(const TSharedPtr<FJsonObject>& Params);
	TSharedPtr<FJsonObject> HandleResourcesList();
	TSharedPtr<FJsonObject> HandleResourceTemplatesList();
	TSharedPtr<FJsonObject> HandleResourcesRead(const TSharedPtr<FJsonObject>& Params, int32& OutErrorCode, FString& OutErrorMessage);
	TSharedPtr<FJsonObject> HandleToolsList();
	TSharedPtr<FJsonObject> HandleToolsCall(const TSharedPtr<FJsonObject>& Params, int32& OutErrorCode, FString& OutErrorMessage);

	static void ExecuteOnGameThread(TFunction<void()> Task);

	static void SendJsonResponse(
		const FHttpResultCallback& OnComplete,
		const TSharedPtr<FJsonObject>& JsonBody,
		EHttpServerResponseCodes StatusCode = EHttpServerResponseCodes::Ok);

	static void SendJsonRpcError(
		const FHttpResultCallback& OnComplete,
		const TSharedPtr<FJsonValue>& IdValue,
		int32 ErrorCode,
		const FString& ErrorMessage,
		EHttpServerResponseCodes StatusCode = EHttpServerResponseCodes::Ok);

	static FString SerializeJson(const TSharedPtr<FJsonObject>& JsonObj);

private:
	TSharedPtr<IHttpRouter> HttpRouter;
	FHttpRouteHandle McpRouteHandle;
	FHttpRouteHandle OptionsRouteHandle;
	FHttpRouteHandle HealthRouteHandle;
	int32 Port = 8765;
	bool bIsRunning = false;
};
