// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class UWorld;
class AActor;
class UBlueprint;
class UDataTable;
class UMaterial;
class UEdGraph;
class UScriptStruct;
class UWidget;

/**
 * Semantic introspection and JSON serialization helpers for the editor world,
 * Content Browser asset registry, Blueprints, and Materials.
 */
class UNREALMCP_API FUnrealMCPIndexer
{
public:
	/**
	 * Builds a semantic hierarchical JSON tree of all actors in the given World Outliner.
	 * Must be called on the Game Thread.
	 */
	static TSharedPtr<FJsonObject> BuildSceneHierarchyJson(
		UWorld* World,
		const FString& ClassFilter = TEXT(""),
		const FString& FolderFilter = TEXT(""),
		bool bIncludeComponents = true);

	/**
	 * Builds a paginated JSON index of Content Browser assets with dependencies and referencers.
	 * Must be called on the Game Thread.
	 */
	static TSharedPtr<FJsonObject> BuildAssetIndexJson(
		const FString& PathPrefix = TEXT("/Game"),
		const FString& ClassFilter = TEXT(""),
		int32 Limit = 250,
		int32 Offset = 0);

	/**
	 * Loads and inspects an asset in depth (metadata, properties, Blueprint graphs, or Material graph).
	 * Must be called on the Game Thread.
	 */
	static TSharedPtr<FJsonObject> InspectAssetJson(
		const FString& AssetPath,
		FString& OutError);

private:
	static TSharedPtr<FJsonObject> SerializeActorNode(
		AActor* Actor,
		const TMap<AActor*, TArray<AActor*>>& ChildrenMap,
		const TSet<AActor*>& IncludedSet,
		bool bIncludeComponents);

	static TSharedPtr<FJsonObject> SerializeTransform(const FTransform& Transform);
	static TSharedPtr<FJsonObject> SerializeVector(const FVector& Vec);
	static TSharedPtr<FJsonObject> SerializeRotator(const FRotator& Rot);

	static TSharedPtr<FJsonObject> SerializeBlueprint(UBlueprint* Blueprint);
	static TSharedPtr<FJsonObject> SerializeWidgetNode(UWidget* Widget);
	static TSharedPtr<FJsonObject> SerializeEdGraph(UEdGraph* Graph);
	static TSharedPtr<FJsonObject> SerializeMaterial(UMaterial* Material);
	static TSharedPtr<FJsonObject> SerializeStruct(UScriptStruct* Struct);
	static TSharedPtr<FJsonObject> SerializeDataTable(UDataTable* DataTable);
	static TSharedPtr<FJsonObject> SerializeObjectProperties(UObject* Object, int32 MaxProperties = 64);

	static void GatherPackageRelations(
		const FName PackageName,
		TArray<FString>& OutDependencies,
		TArray<FString>& OutReferencers);
};
