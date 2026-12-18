// Copyright Epic Games, Inc. All Rights Reserved.

#include "UnrealMCPServer.h"

#include "Async/Async.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "HttpServerModule.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UnrealMCPIndexer.h"
#include "UnrealMCPModule.h"
#include "UnrealMCPSettings.h"
#include "UnrealMCPToolExecutor.h"

namespace UnrealMCPServerInternal
{
	constexpr const TCHAR* ProtocolVersion = TEXT("2024-11-05");

	void AddCorsHeaders(FHttpServerResponse& Response)
	{
		Response.Headers.Add(TEXT("Access-Control-Allow-Origin"), { TEXT("*") });
		Response.Headers.Add(TEXT("Access-Control-Allow-Methods"), { TEXT("POST, GET, OPTIONS") });
		Response.Headers.Add(TEXT("Access-Control-Allow-Headers"), { TEXT("Content-Type, Authorization") });
	}
}

FUnrealMCPServer::~FUnrealMCPServer()
{
	Stop();
}

bool FUnrealMCPServer::Start(int32 InPort)
{
	if (bIsRunning)
	{
		return true;
	}

	Port = InPort;
	FHttpServerModule& HttpServerModule = FHttpServerModule::Get();
	HttpRouter = HttpServerModule.GetHttpRouter(Port);
	if (!HttpRouter.IsValid())
	{
		UE_LOG(LogUnrealMCP, Error, TEXT("Failed to acquire HTTP router on port %d."), Port);
		return false;
	}

	McpRouteHandle = HttpRouter->BindRoute(
		FHttpPath(TEXT("/mcp")),
		EHttpServerRequestVerbs::VERB_POST,
		FHttpRequestHandler::CreateRaw(this, &FUnrealMCPServer::HandleMcpRequest));

	OptionsRouteHandle = HttpRouter->BindRoute(
		FHttpPath(TEXT("/mcp")),
		EHttpServerRequestVerbs::VERB_OPTIONS,
		FHttpRequestHandler::CreateRaw(this, &FUnrealMCPServer::HandleCorsPreflight));

	HealthRouteHandle = HttpRouter->BindRoute(
		FHttpPath(TEXT("/health")),
		EHttpServerRequestVerbs::VERB_GET,
		FHttpRequestHandler::CreateRaw(this, &FUnrealMCPServer::HandleHealthRequest));

	HttpServerModule.StartAllListeners();
	bIsRunning = true;

	UE_LOG(LogUnrealMCP, Log, TEXT("UnrealMCP server started at http://127.0.0.1:%d/mcp"), Port);
	return true;
}

void FUnrealMCPServer::Stop()
{
	if (!bIsRunning)
	{
		return;
	}

	if (HttpRouter.IsValid())
	{
		if (McpRouteHandle.IsValid())
		{
			HttpRouter->UnbindRoute(McpRouteHandle);
		}
		if (OptionsRouteHandle.IsValid())
		{
			HttpRouter->UnbindRoute(OptionsRouteHandle);
		}
		if (HealthRouteHandle.IsValid())
		{
			HttpRouter->UnbindRoute(HealthRouteHandle);
		}
		HttpRouter.Reset();
	}

	bIsRunning = false;
	UE_LOG(LogUnrealMCP, Log, TEXT("UnrealMCP server stopped."));
}

bool FUnrealMCPServer::HandleCorsPreflight(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
{
	TUniquePtr<FHttpServerResponse> Response = FHttpServerResponse::Create(FString(), TEXT("text/plain"));
	Response->Code = EHttpServerResponseCodes::NoContent;
	UnrealMCPServerInternal::AddCorsHeaders(*Response);
	OnComplete(MoveTemp(Response));
	return true;
}

bool FUnrealMCPServer::HandleHealthRequest(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
{
	TSharedPtr<FJsonObject> HealthObj = MakeShared<FJsonObject>();
	HealthObj->SetStringField(TEXT("status"), TEXT("ok"));
	HealthObj->SetStringField(TEXT("server"), TEXT("UnrealMCP"));
	HealthObj->SetNumberField(TEXT("port"), Port);
	SendJsonResponse(OnComplete, HealthObj, EHttpServerResponseCodes::Ok);
	return true;
}

bool FUnrealMCPServer::HandleMcpRequest(const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete)
{
	FUTF8ToTCHAR Converter(reinterpret_cast<const ANSICHAR*>(Request.Body.GetData()), Request.Body.Num());
	const FString BodyStr(Converter.Length(), Converter.Get());

	TSharedPtr<FJsonObject> RequestObj;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(BodyStr);
	if (!FJsonSerializer::Deserialize(Reader, RequestObj) || !RequestObj.IsValid())
	{
		SendJsonRpcError(OnComplete, nullptr, -32700, TEXT("Parse error: invalid JSON payload."));
		return true;
	}

	FString JsonRpcVersion;
	if (!RequestObj->TryGetStringField(TEXT("jsonrpc"), JsonRpcVersion) || JsonRpcVersion != TEXT("2.0"))
	{
		const TSharedPtr<FJsonValue> IdVal = RequestObj->TryGetField(TEXT("id"));
		SendJsonRpcError(OnComplete, IdVal, -32600, TEXT("Invalid Request: 'jsonrpc' must be '2.0'."));
		return true;
	}

	FString Method;
	if (!RequestObj->TryGetStringField(TEXT("method"), Method) || Method.IsEmpty())
	{
		const TSharedPtr<FJsonValue> IdVal = RequestObj->TryGetField(TEXT("id"));
		SendJsonRpcError(OnComplete, IdVal, -32600, TEXT("Invalid Request: missing 'method'."));
		return true;
	}

	// JSON-RPC notifications (no 'id' field) require no result body.
	if (!RequestObj->HasField(TEXT("id")))
	{
		TUniquePtr<FHttpServerResponse> AckResponse = FHttpServerResponse::Create(FString(), TEXT("application/json"));
		AckResponse->Code = EHttpServerResponseCodes::Accepted;
		UnrealMCPServerInternal::AddCorsHeaders(*AckResponse);
		OnComplete(MoveTemp(AckResponse));
		return true;
	}

	DispatchJsonRpcOnGameThread(RequestObj, OnComplete);
	return true;
}

void FUnrealMCPServer::DispatchJsonRpcOnGameThread(
	const TSharedPtr<FJsonObject>& RequestObj,
	const FHttpResultCallback& OnComplete)
{
	ExecuteOnGameThread([this, RequestObj, OnComplete]()
	{
		const TSharedPtr<FJsonObject> ResponseObj = ProcessJsonRpcRequest(RequestObj);
		SendJsonResponse(OnComplete, ResponseObj, EHttpServerResponseCodes::Ok);
	});
}

TSharedPtr<FJsonObject> FUnrealMCPServer::ProcessJsonRpcRequest(const TSharedPtr<FJsonObject>& RequestObj)
{
	check(IsInGameThread());

	const TSharedPtr<FJsonValue> IdValue = RequestObj->TryGetField(TEXT("id"));
	FString Method;
	RequestObj->TryGetStringField(TEXT("method"), Method);

	TSharedPtr<FJsonObject> Params;
	if (RequestObj->HasTypedField<EJson::Object>(TEXT("params")))
	{
		Params = RequestObj->GetObjectField(TEXT("params"));
	}
	else
	{
		Params = MakeShared<FJsonObject>();
	}

	TSharedPtr<FJsonObject> ResultObj;
	int32 ErrorCode = 0;
	FString ErrorMessage;

	if (Method == TEXT("initialize"))
	{
		ResultObj = HandleInitialize(Params);
	}
	else if (Method == TEXT("ping"))
	{
		ResultObj = MakeShared<FJsonObject>();
	}
	else if (Method == TEXT("resources/list"))
	{
		ResultObj = HandleResourcesList();
	}
	else if (Method == TEXT("resources/templates/list"))
	{
		ResultObj = HandleResourceTemplatesList();
	}
	else if (Method == TEXT("resources/read"))
	{
		ResultObj = HandleResourcesRead(Params, ErrorCode, ErrorMessage);
	}
	else if (Method == TEXT("tools/list"))
	{
		ResultObj = HandleToolsList();
	}
	else if (Method == TEXT("tools/call"))
	{
		ResultObj = HandleToolsCall(Params, ErrorCode, ErrorMessage);
	}
	else
	{
		ErrorCode = -32601;
		ErrorMessage = FString::Printf(TEXT("Method not found: '%s'."), *Method);
	}

	TSharedPtr<FJsonObject> RpcResponse = MakeShared<FJsonObject>();
	RpcResponse->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
	if (IdValue.IsValid())
	{
		RpcResponse->SetField(TEXT("id"), IdValue);
	}
	else
	{
		RpcResponse->SetField(TEXT("id"), MakeShared<FJsonValueNull>());
	}

	if (ErrorCode != 0)
	{
		TSharedPtr<FJsonObject> ErrObj = MakeShared<FJsonObject>();
		ErrObj->SetNumberField(TEXT("code"), ErrorCode);
		ErrObj->SetStringField(TEXT("message"), ErrorMessage);
		RpcResponse->SetObjectField(TEXT("error"), ErrObj);
	}
	else
	{
		RpcResponse->SetObjectField(TEXT("result"), ResultObj ? ResultObj : MakeShared<FJsonObject>());
	}

	return RpcResponse;
}

TSharedPtr<FJsonObject> FUnrealMCPServer::HandleInitialize(const TSharedPtr<FJsonObject>& Params)
{
	TSharedPtr<FJsonObject> Capabilities = MakeShared<FJsonObject>();
	Capabilities->SetObjectField(TEXT("resources"), MakeShared<FJsonObject>());
	Capabilities->SetObjectField(TEXT("tools"), MakeShared<FJsonObject>());

	TSharedPtr<FJsonObject> ServerInfo = MakeShared<FJsonObject>();
	ServerInfo->SetStringField(TEXT("name"), TEXT("UnrealMCP"));
	ServerInfo->SetStringField(TEXT("version"), TEXT("1.0.0"));

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("protocolVersion"), UnrealMCPServerInternal::ProtocolVersion);
	Result->SetObjectField(TEXT("capabilities"), Capabilities);
	Result->SetObjectField(TEXT("serverInfo"), ServerInfo);
	return Result;
}

TSharedPtr<FJsonObject> FUnrealMCPServer::HandleResourcesList()
{
	auto MakeResource = [](const FString& Uri, const FString& Name, const FString& Desc)
	{
		TSharedPtr<FJsonObject> Res = MakeShared<FJsonObject>();
		Res->SetStringField(TEXT("uri"), Uri);
		Res->SetStringField(TEXT("name"), Name);
		Res->SetStringField(TEXT("description"), Desc);
		Res->SetStringField(TEXT("mimeType"), TEXT("application/json"));
		return MakeShared<FJsonValueObject>(Res);
	};

	TArray<TSharedPtr<FJsonValue>> Resources;
	Resources.Add(MakeResource(
		TEXT("unreal://scene/hierarchy"),
		TEXT("Current Level Scene Hierarchy"),
		TEXT("Semantic World Outliner actor tree with transforms, bounds, tags, classes, and components.")));
	Resources.Add(MakeResource(
		TEXT("unreal://assets/index"),
		TEXT("Content Browser Asset Index"),
		TEXT("Semantic index of /Game assets with package dependencies and referencers.")));

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetArrayField(TEXT("resources"), Resources);
	return Result;
}

TSharedPtr<FJsonObject> FUnrealMCPServer::HandleResourceTemplatesList()
{
	TSharedPtr<FJsonObject> Template = MakeShared<FJsonObject>();
	Template->SetStringField(TEXT("uriTemplate"), TEXT("unreal://asset/{path}"));
	Template->SetStringField(TEXT("name"), TEXT("Inspect Unreal Asset"));
	Template->SetStringField(TEXT("description"), TEXT("Deep semantic inspection of a Blueprint, Material, or UObject asset (e.g. unreal://asset//Game/BP_Player.BP_Player)."));
	Template->SetStringField(TEXT("mimeType"), TEXT("application/json"));

	TArray<TSharedPtr<FJsonValue>> Templates;
	Templates.Add(MakeShared<FJsonValueObject>(Template));

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetArrayField(TEXT("resourceTemplates"), Templates);
	return Result;
}

TSharedPtr<FJsonObject> FUnrealMCPServer::HandleResourcesRead(
	const TSharedPtr<FJsonObject>& Params,
	int32& OutErrorCode,
	FString& OutErrorMessage)
{
	FString Uri;
	if (!Params->TryGetStringField(TEXT("uri"), Uri) || Uri.IsEmpty())
	{
		OutErrorCode = -32602;
		OutErrorMessage = TEXT("Invalid params: 'uri' is required.");
		return nullptr;
	}

	TSharedPtr<FJsonObject> Payload;
	if (Uri == TEXT("unreal://scene/hierarchy"))
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World)
		{
			OutErrorCode = -32603;
			OutErrorMessage = TEXT("No active editor world is available.");
			return nullptr;
		}
		Payload = FUnrealMCPIndexer::BuildSceneHierarchyJson(World);
	}
	else if (Uri == TEXT("unreal://assets/index"))
	{
		const UUnrealMCPSettings* Settings = GetDefault<UUnrealMCPSettings>();
		const int32 Limit = Settings ? Settings->DefaultAssetIndexLimit : 250;
		Payload = FUnrealMCPIndexer::BuildAssetIndexJson(TEXT("/Game"), TEXT(""), Limit, 0);
	}
	else if (Uri.StartsWith(TEXT("unreal://asset/")))
	{
		FString AssetPath = Uri.RightChop(FCString::Strlen(TEXT("unreal://asset/")));
		if (!AssetPath.StartsWith(TEXT("/")))
		{
			AssetPath = TEXT("/") + AssetPath;
		}
		FString InspectErr;
		Payload = FUnrealMCPIndexer::InspectAssetJson(AssetPath, InspectErr);
		if (!Payload.IsValid())
		{
			OutErrorCode = -32602;
			OutErrorMessage = InspectErr;
			return nullptr;
		}
	}
	else
	{
		OutErrorCode = -32602;
		OutErrorMessage = FString::Printf(TEXT("Unknown resource URI: '%s'."), *Uri);
		return nullptr;
	}

	TSharedPtr<FJsonObject> ContentItem = MakeShared<FJsonObject>();
	ContentItem->SetStringField(TEXT("uri"), Uri);
	ContentItem->SetStringField(TEXT("mimeType"), TEXT("application/json"));
	ContentItem->SetStringField(TEXT("text"), SerializeJson(Payload));

	TArray<TSharedPtr<FJsonValue>> Contents;
	Contents.Add(MakeShared<FJsonValueObject>(ContentItem));

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetArrayField(TEXT("contents"), Contents);
	return Result;
}

TSharedPtr<FJsonObject> FUnrealMCPServer::HandleToolsList()
{
	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetArrayField(TEXT("tools"), FUnrealMCPToolExecutor::GetToolDefinitions());
	return Result;
}

TSharedPtr<FJsonObject> FUnrealMCPServer::HandleToolsCall(
	const TSharedPtr<FJsonObject>& Params,
	int32& OutErrorCode,
	FString& OutErrorMessage)
{
	FString ToolName;
	if (!Params->TryGetStringField(TEXT("name"), ToolName) || ToolName.IsEmpty())
	{
		OutErrorCode = -32602;
		OutErrorMessage = TEXT("Invalid params: tool 'name' is required.");
		return nullptr;
	}

	TSharedPtr<FJsonObject> Arguments;
	if (Params->HasTypedField<EJson::Object>(TEXT("arguments")))
	{
		Arguments = Params->GetObjectField(TEXT("arguments"));
	}

	const FMCPToolResult ToolResult = FUnrealMCPToolExecutor::ExecuteTool(ToolName, Arguments);

	TSharedPtr<FJsonObject> TextItem = MakeShared<FJsonObject>();
	TextItem->SetStringField(TEXT("type"), TEXT("text"));

	if (ToolResult.bSuccess)
	{
		TextItem->SetStringField(TEXT("text"), SerializeJson(ToolResult.Payload));
	}
	else
	{
		TSharedPtr<FJsonObject> ErrPayload = MakeShared<FJsonObject>();
		ErrPayload->SetStringField(TEXT("error"), ToolResult.ErrorMessage);
		TextItem->SetStringField(TEXT("text"), SerializeJson(ErrPayload));
	}

	TArray<TSharedPtr<FJsonValue>> ContentArr;
	ContentArr.Add(MakeShared<FJsonValueObject>(TextItem));

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetArrayField(TEXT("content"), ContentArr);
	Result->SetBoolField(TEXT("isError"), !ToolResult.bSuccess);
	return Result;
}

void FUnrealMCPServer::ExecuteOnGameThread(TFunction<void()> Task)
{
	if (IsInGameThread())
	{
		Task();
		return;
	}

	AsyncTask(ENamedThreads::GameThread, MoveTemp(Task));
}

void FUnrealMCPServer::SendJsonResponse(
	const FHttpResultCallback& OnComplete,
	const TSharedPtr<FJsonObject>& JsonBody,
	EHttpServerResponseCodes StatusCode)
{
	const FString BodyText = SerializeJson(JsonBody);
	TUniquePtr<FHttpServerResponse> Response = FHttpServerResponse::Create(BodyText, TEXT("application/json"));
	Response->Code = StatusCode;
	UnrealMCPServerInternal::AddCorsHeaders(*Response);
	OnComplete(MoveTemp(Response));
}

void FUnrealMCPServer::SendJsonRpcError(
	const FHttpResultCallback& OnComplete,
	const TSharedPtr<FJsonValue>& IdValue,
	int32 ErrorCode,
	const FString& ErrorMessage,
	EHttpServerResponseCodes StatusCode)
{
	TSharedPtr<FJsonObject> ErrObj = MakeShared<FJsonObject>();
	ErrObj->SetNumberField(TEXT("code"), ErrorCode);
	ErrObj->SetStringField(TEXT("message"), ErrorMessage);

	TSharedPtr<FJsonObject> RpcResponse = MakeShared<FJsonObject>();
	RpcResponse->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
	RpcResponse->SetField(TEXT("id"), IdValue.IsValid() ? IdValue : MakeShared<FJsonValueNull>());
	RpcResponse->SetObjectField(TEXT("error"), ErrObj);

	SendJsonResponse(OnComplete, RpcResponse, StatusCode);
}

FString FUnrealMCPServer::SerializeJson(const TSharedPtr<FJsonObject>& JsonObj)
{
	if (!JsonObj.IsValid())
	{
		return TEXT("{}");
	}
	FString OutputString;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutputString);
	FJsonSerializer::Serialize(JsonObj.ToSharedRef(), Writer);
	return OutputString;
}
