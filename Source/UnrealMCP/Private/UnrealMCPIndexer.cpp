// Copyright Epic Games, Inc. All Rights Reserved.

#include "UnrealMCPIndexer.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/ARFilter.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/WidgetTree.h"
#include "Components/BorderSlot.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/OverlaySlot.h"
#include "Components/PanelWidget.h"
#include "Components/SceneComponent.h"
#include "Components/UniformGridSlot.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/Widget.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "Engine/Blueprint.h"
#include "Engine/DataTable.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "MaterialShared.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "WidgetBlueprint.h"

namespace UnrealMCPIndexerInternal
{
	FString PinDirectionToString(EEdGraphPinDirection Direction)
	{
		return Direction == EGPD_Input ? TEXT("Input") : TEXT("Output");
	}

	FString BlueprintTypeToString(EBlueprintType Type)
	{
		switch (Type)
		{
		case BPTYPE_Normal: return TEXT("Normal");
		case BPTYPE_Const: return TEXT("Const");
		case BPTYPE_MacroLibrary: return TEXT("MacroLibrary");
		case BPTYPE_Interface: return TEXT("Interface");
		case BPTYPE_LevelScript: return TEXT("LevelScript");
		case BPTYPE_FunctionLibrary: return TEXT("FunctionLibrary");
		default: return TEXT("Unknown");
		}
	}

	FString MobilityToString(EComponentMobility::Type Mobility)
	{
		switch (Mobility)
		{
		case EComponentMobility::Static: return TEXT("Static");
		case EComponentMobility::Stationary: return TEXT("Stationary");
		case EComponentMobility::Movable: return TEXT("Movable");
		default: return TEXT("Unknown");
		}
	}

	FString BlueprintStatusToString(EBlueprintStatus Status)
	{
		switch (Status)
		{
		case BS_Unknown: return TEXT("Unknown");
		case BS_Dirty: return TEXT("Dirty");
		case BS_Error: return TEXT("Error");
		case BS_UpToDate: return TEXT("UpToDate");
		case BS_BeingCreated: return TEXT("BeingCreated");
		case BS_UpToDateWithWarnings: return TEXT("UpToDateWithWarnings");
		default: return TEXT("Unknown");
		}
	}

	FString HAlignToString(EHorizontalAlignment Align)
	{
		switch (Align)
		{
		case HAlign_Fill: return TEXT("Fill");
		case HAlign_Left: return TEXT("Left");
		case HAlign_Center: return TEXT("Center");
		case HAlign_Right: return TEXT("Right");
		default: return TEXT("Fill");
		}
	}

	FString VAlignToString(EVerticalAlignment Align)
	{
		switch (Align)
		{
		case VAlign_Fill: return TEXT("Fill");
		case VAlign_Top: return TEXT("Top");
		case VAlign_Center: return TEXT("Center");
		case VAlign_Bottom: return TEXT("Bottom");
		default: return TEXT("Fill");
		}
	}

	TSharedPtr<FJsonObject> MakeMarginJson(const FMargin& Margin)
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetNumberField(TEXT("left"), Margin.Left);
		Obj->SetNumberField(TEXT("top"), Margin.Top);
		Obj->SetNumberField(TEXT("right"), Margin.Right);
		Obj->SetNumberField(TEXT("bottom"), Margin.Bottom);
		return Obj;
	}

	TArray<TSharedPtr<FJsonValue>> StringsToJsonArray(const TArray<FString>& Strings)
	{
		TArray<TSharedPtr<FJsonValue>> Result;
		Result.Reserve(Strings.Num());
		for (const FString& Str : Strings)
		{
			Result.Add(MakeShared<FJsonValueString>(Str));
		}
		return Result;
	}
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::BuildSceneHierarchyJson(
	UWorld* World,
	const FString& ClassFilter,
	const FString& FolderFilter,
	bool bIncludeComponents)
{
	TSharedPtr<FJsonObject> RootObj = MakeShared<FJsonObject>();
	if (!World)
	{
		RootObj->SetStringField(TEXT("error"), TEXT("No active editor world."));
		return RootObj;
	}

	RootObj->SetStringField(TEXT("worldName"), World->GetMapName());
	RootObj->SetStringField(TEXT("worldPath"), World->GetPathName());

	TArray<AActor*> FilteredActors;
	TSet<AActor*> IncludedSet;
	TMap<AActor*, TArray<AActor*>> ChildrenMap;

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (!IsValid(Actor))
		{
			continue;
		}

		if (!ClassFilter.IsEmpty())
		{
			const FString ClassName = Actor->GetClass()->GetName();
			const FString ClassPath = Actor->GetClass()->GetPathName();
			if (!ClassName.Contains(ClassFilter, ESearchCase::IgnoreCase) &&
				!ClassPath.Contains(ClassFilter, ESearchCase::IgnoreCase))
			{
				continue;
			}
		}

		if (!FolderFilter.IsEmpty())
		{
			const FString Folder = Actor->GetFolderPath().ToString();
			if (!Folder.StartsWith(FolderFilter, ESearchCase::IgnoreCase))
			{
				continue;
			}
		}

		FilteredActors.Add(Actor);
		IncludedSet.Add(Actor);
	}

	for (AActor* Actor : FilteredActors)
	{
		AActor* Parent = Actor->GetAttachParentActor();
		if (Parent && IncludedSet.Contains(Parent))
		{
			ChildrenMap.FindOrAdd(Parent).Add(Actor);
		}
	}

	TArray<TSharedPtr<FJsonValue>> RootActorNodes;
	for (AActor* Actor : FilteredActors)
	{
		AActor* Parent = Actor->GetAttachParentActor();
		if (!Parent || !IncludedSet.Contains(Parent))
		{
			RootActorNodes.Add(MakeShared<FJsonValueObject>(
				SerializeActorNode(Actor, ChildrenMap, IncludedSet, bIncludeComponents)));
		}
	}

	RootObj->SetNumberField(TEXT("actorCount"), FilteredActors.Num());
	RootObj->SetArrayField(TEXT("actors"), RootActorNodes);
	return RootObj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeActorNode(
	AActor* Actor,
	const TMap<AActor*, TArray<AActor*>>& ChildrenMap,
	const TSet<AActor*>& IncludedSet,
	bool bIncludeComponents)
{
	TSharedPtr<FJsonObject> Node = MakeShared<FJsonObject>();
	Node->SetStringField(TEXT("name"), Actor->GetName());
	Node->SetStringField(TEXT("label"), Actor->GetActorLabel());
	Node->SetStringField(TEXT("class"), Actor->GetClass()->GetPathName());
	Node->SetStringField(TEXT("folderPath"), Actor->GetFolderPath().ToString());

	if (const AActor* Parent = Actor->GetAttachParentActor())
	{
		Node->SetStringField(TEXT("parentActor"), Parent->GetName());
	}

	TArray<TSharedPtr<FJsonValue>> TagsArr;
	for (const FName& Tag : Actor->Tags)
	{
		TagsArr.Add(MakeShared<FJsonValueString>(Tag.ToString()));
	}
	Node->SetArrayField(TEXT("tags"), TagsArr);

	Node->SetObjectField(TEXT("transform"), SerializeTransform(Actor->GetActorTransform()));

	FVector Origin = FVector::ZeroVector;
	FVector Extent = FVector::ZeroVector;
	Actor->GetActorBounds(false, Origin, Extent);

	TSharedPtr<FJsonObject> BoundsObj = MakeShared<FJsonObject>();
	BoundsObj->SetObjectField(TEXT("origin"), SerializeVector(Origin));
	BoundsObj->SetObjectField(TEXT("boxExtent"), SerializeVector(Extent));
	Node->SetObjectField(TEXT("bounds"), BoundsObj);

	if (bIncludeComponents)
	{
		TArray<TSharedPtr<FJsonValue>> CompArr;
		TInlineComponentArray<UActorComponent*> Components;
		Actor->GetComponents(Components);
		for (UActorComponent* Comp : Components)
		{
			if (!IsValid(Comp))
			{
				continue;
			}

			TSharedPtr<FJsonObject> CompObj = MakeShared<FJsonObject>();
			CompObj->SetStringField(TEXT("name"), Comp->GetName());
			CompObj->SetStringField(TEXT("class"), Comp->GetClass()->GetPathName());

			if (const USceneComponent* SceneComp = Cast<USceneComponent>(Comp))
			{
				CompObj->SetStringField(TEXT("mobility"), UnrealMCPIndexerInternal::MobilityToString(SceneComp->Mobility));
				CompObj->SetObjectField(TEXT("relativeTransform"), SerializeTransform(SceneComp->GetRelativeTransform()));
				if (const USceneComponent* AttachParent = SceneComp->GetAttachParent())
				{
					CompObj->SetStringField(TEXT("attachParent"), AttachParent->GetName());
				}
			}

			CompArr.Add(MakeShared<FJsonValueObject>(CompObj));
		}
		Node->SetArrayField(TEXT("components"), CompArr);
	}

	TArray<TSharedPtr<FJsonValue>> ChildrenArr;
	if (const TArray<AActor*>* Children = ChildrenMap.Find(Actor))
	{
		for (AActor* Child : *Children)
		{
			if (IsValid(Child) && IncludedSet.Contains(Child))
			{
				ChildrenArr.Add(MakeShared<FJsonValueObject>(
					SerializeActorNode(Child, ChildrenMap, IncludedSet, bIncludeComponents)));
			}
		}
	}
	Node->SetArrayField(TEXT("children"), ChildrenArr);

	return Node;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::BuildAssetIndexJson(
	const FString& PathPrefix,
	const FString& ClassFilter,
	int32 Limit,
	int32 Offset)
{
	FAssetRegistryModule& AssetRegistryModule =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

	FARFilter Filter;
	Filter.PackagePaths.Add(FName(*PathPrefix));
	Filter.bRecursivePaths = true;

	TArray<FAssetData> AllAssets;
	AssetRegistry.GetAssets(Filter, AllAssets);

	TArray<FAssetData> MatchingAssets;
	MatchingAssets.Reserve(AllAssets.Num());
	for (const FAssetData& AssetData : AllAssets)
	{
		const FString AssetClassStr = AssetData.AssetClassPath.GetAssetName().ToString();
		if (!ClassFilter.IsEmpty() && !AssetClassStr.Contains(ClassFilter, ESearchCase::IgnoreCase))
		{
			continue;
		}
		MatchingAssets.Add(AssetData);
	}

	MatchingAssets.Sort([](const FAssetData& A, const FAssetData& B)
	{
		return A.GetObjectPathString() < B.GetObjectPathString();
	});

	const int32 SafeOffset = FMath::Max(0, Offset);
	const int32 SafeLimit = FMath::Clamp(Limit, 1, 5000);
	const int32 EndIndex = FMath::Min(MatchingAssets.Num(), SafeOffset + SafeLimit);

	TArray<TSharedPtr<FJsonValue>> AssetArr;
	for (int32 Index = SafeOffset; Index < EndIndex; ++Index)
	{
		const FAssetData& Asset = MatchingAssets[Index];
		TSharedPtr<FJsonObject> AssetObj = MakeShared<FJsonObject>();
		AssetObj->SetStringField(TEXT("assetName"), Asset.AssetName.ToString());
		AssetObj->SetStringField(TEXT("packageName"), Asset.PackageName.ToString());
		AssetObj->SetStringField(TEXT("objectPath"), Asset.GetObjectPathString());
		AssetObj->SetStringField(TEXT("assetClass"), Asset.AssetClassPath.GetAssetName().ToString());
		AssetObj->SetStringField(TEXT("assetClassPath"), Asset.AssetClassPath.ToString());

		TArray<FString> Dependencies;
		TArray<FString> Referencers;
		GatherPackageRelations(Asset.PackageName, Dependencies, Referencers);
		AssetObj->SetArrayField(TEXT("dependencies"), UnrealMCPIndexerInternal::StringsToJsonArray(Dependencies));
		AssetObj->SetArrayField(TEXT("referencers"), UnrealMCPIndexerInternal::StringsToJsonArray(Referencers));

		AssetArr.Add(MakeShared<FJsonValueObject>(AssetObj));
	}

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("pathPrefix"), PathPrefix);
	Result->SetNumberField(TEXT("totalCount"), MatchingAssets.Num());
	Result->SetNumberField(TEXT("offset"), SafeOffset);
	Result->SetNumberField(TEXT("returnedCount"), AssetArr.Num());
	Result->SetArrayField(TEXT("assets"), AssetArr);
	return Result;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::InspectAssetJson(const FString& AssetPath, FString& OutError)
{
	if (AssetPath.IsEmpty())
	{
		OutError = TEXT("AssetPath cannot be empty.");
		return nullptr;
	}

	UObject* AssetObject = StaticLoadObject(UObject::StaticClass(), nullptr, *AssetPath);
	if (!AssetObject)
	{
		// Also try appending .AssetName when caller passes a package path like /Game/Folder/BP_Foo
		const FString ShortName = FPackageName::GetShortName(AssetPath);
		if (!AssetPath.Contains(TEXT(".")) && !ShortName.IsEmpty())
		{
			const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *AssetPath, *ShortName);
			AssetObject = StaticLoadObject(UObject::StaticClass(), nullptr, *ObjectPath);
		}
	}

	if (!AssetObject)
	{
		OutError = FString::Printf(TEXT("Failed to load asset at path '%s'."), *AssetPath);
		return nullptr;
	}

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("name"), AssetObject->GetName());
	Result->SetStringField(TEXT("path"), AssetObject->GetPathName());
	Result->SetStringField(TEXT("class"), AssetObject->GetClass()->GetPathName());

	if (const UPackage* Pkg = AssetObject->GetPackage())
	{
		Result->SetStringField(TEXT("packageName"), Pkg->GetName());
		TArray<FString> Dependencies;
		TArray<FString> Referencers;
		GatherPackageRelations(Pkg->GetFName(), Dependencies, Referencers);
		Result->SetArrayField(TEXT("dependencies"), UnrealMCPIndexerInternal::StringsToJsonArray(Dependencies));
		Result->SetArrayField(TEXT("referencers"), UnrealMCPIndexerInternal::StringsToJsonArray(Referencers));
	}

	Result->SetObjectField(TEXT("properties"), SerializeObjectProperties(AssetObject));

	if (UBlueprint* Blueprint = Cast<UBlueprint>(AssetObject))
	{
		Result->SetStringField(TEXT("semanticType"), Cast<UWidgetBlueprint>(Blueprint) ? TEXT("WidgetBlueprint") : TEXT("Blueprint"));
		Result->SetObjectField(TEXT("blueprint"), SerializeBlueprint(Blueprint));
	}
	else if (UMaterial* Material = Cast<UMaterial>(AssetObject))
	{
		Result->SetStringField(TEXT("semanticType"), TEXT("Material"));
		Result->SetObjectField(TEXT("material"), SerializeMaterial(Material));
	}
	else if (UScriptStruct* ScriptStruct = Cast<UScriptStruct>(AssetObject))
	{
		Result->SetStringField(TEXT("semanticType"), TEXT("Struct"));
		Result->SetObjectField(TEXT("struct"), SerializeStruct(ScriptStruct));
	}
	else if (UDataTable* DataTable = Cast<UDataTable>(AssetObject))
	{
		Result->SetStringField(TEXT("semanticType"), TEXT("DataTable"));
		Result->SetObjectField(TEXT("dataTable"), SerializeDataTable(DataTable));
	}
	else
	{
		Result->SetStringField(TEXT("semanticType"), AssetObject->GetClass()->GetName());
	}

	return Result;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeBlueprint(UBlueprint* Blueprint)
{
	TSharedPtr<FJsonObject> BpObj = MakeShared<FJsonObject>();
	BpObj->SetStringField(TEXT("blueprintType"), UnrealMCPIndexerInternal::BlueprintTypeToString(Blueprint->BlueprintType));
	BpObj->SetStringField(TEXT("parentClass"), Blueprint->ParentClass ? Blueprint->ParentClass->GetPathName() : TEXT("None"));
	BpObj->SetStringField(TEXT("generatedClass"), Blueprint->GeneratedClass ? Blueprint->GeneratedClass->GetPathName() : TEXT("None"));

	// Variables
	TArray<TSharedPtr<FJsonValue>> VarsArr;
	for (const FBPVariableDescription& VarDesc : Blueprint->NewVariables)
	{
		TSharedPtr<FJsonObject> VarObj = MakeShared<FJsonObject>();
		VarObj->SetStringField(TEXT("name"), VarDesc.VarName.ToString());
		VarObj->SetStringField(TEXT("category"), VarDesc.Category.ToString());
		VarObj->SetStringField(TEXT("pinCategory"), VarDesc.VarType.PinCategory.ToString());
		if (VarDesc.VarType.PinSubCategoryObject.IsValid())
		{
			VarObj->SetStringField(TEXT("subCategoryObject"), VarDesc.VarType.PinSubCategoryObject->GetPathName());
		}
		VarObj->SetStringField(TEXT("defaultValue"), VarDesc.DefaultValue);
		VarsArr.Add(MakeShared<FJsonValueObject>(VarObj));
	}
	BpObj->SetArrayField(TEXT("variables"), VarsArr);

	// Implemented Interfaces
	TArray<TSharedPtr<FJsonValue>> InterfacesArr;
	for (const FBPInterfaceDescription& InterfaceDesc : Blueprint->ImplementedInterfaces)
	{
		if (InterfaceDesc.Interface)
		{
			InterfacesArr.Add(MakeShared<FJsonValueString>(InterfaceDesc.Interface->GetPathName()));
		}
	}
	BpObj->SetArrayField(TEXT("interfaces"), InterfacesArr);

	// Simple Construction Script Components
	TArray<TSharedPtr<FJsonValue>> ScsArr;
	if (Blueprint->SimpleConstructionScript)
	{
		for (USCS_Node* ScsNode : Blueprint->SimpleConstructionScript->GetAllNodes())
		{
			if (!ScsNode)
			{
				continue;
			}
			TSharedPtr<FJsonObject> ScsObj = MakeShared<FJsonObject>();
			ScsObj->SetStringField(TEXT("variableName"), ScsNode->GetVariableName().ToString());
			ScsObj->SetStringField(TEXT("componentClass"), ScsNode->ComponentClass ? ScsNode->ComponentClass->GetPathName() : TEXT("None"));
			ScsObj->SetStringField(TEXT("parentVariableName"), ScsNode->ParentComponentOrVariableName.ToString());
			ScsArr.Add(MakeShared<FJsonValueObject>(ScsObj));
		}
	}
	BpObj->SetArrayField(TEXT("components"), ScsArr);

	// Graphs (UbergraphPages, FunctionGraphs, MacroGraphs)
	TArray<TSharedPtr<FJsonValue>> GraphsArr;
	auto AppendGraphs = [&GraphsArr](const TArray<UEdGraph*>& Graphs, const FString& Category)
	{
		for (UEdGraph* Graph : Graphs)
		{
			if (Graph)
			{
				TSharedPtr<FJsonObject> GraphObj = SerializeEdGraph(Graph);
				GraphObj->SetStringField(TEXT("graphCategory"), Category);
				GraphsArr.Add(MakeShared<FJsonValueObject>(GraphObj));
			}
		}
	};

	AppendGraphs(Blueprint->UbergraphPages, TEXT("EventGraph"));
	AppendGraphs(Blueprint->FunctionGraphs, TEXT("Function"));
	AppendGraphs(Blueprint->MacroGraphs, TEXT("Macro"));
	AppendGraphs(Blueprint->DelegateSignatureGraphs, TEXT("DelegateSignature"));
	BpObj->SetArrayField(TEXT("graphs"), GraphsArr);

	BpObj->SetStringField(TEXT("compileStatus"), UnrealMCPIndexerInternal::BlueprintStatusToString(Blueprint->Status));
	TArray<TSharedPtr<FJsonValue>> CompileErrors;
	TArray<UEdGraph*> AllGraphs;
	Blueprint->GetAllGraphs(AllGraphs);
	for (UEdGraph* Graph : AllGraphs)
	{
		if (!Graph)
		{
			continue;
		}
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && Node->bHasCompilerMessage)
			{
				CompileErrors.Add(MakeShared<FJsonValueString>(
					FString::Printf(TEXT("[%s] %s: %s"), *Graph->GetName(), *Node->GetName(), *Node->ErrorMsg)));
			}
		}
	}
	BpObj->SetArrayField(TEXT("compileErrors"), CompileErrors);

	if (UWidgetBlueprint* WidgetBP = Cast<UWidgetBlueprint>(Blueprint))
	{
		if (WidgetBP->WidgetTree && WidgetBP->WidgetTree->RootWidget)
		{
			BpObj->SetObjectField(TEXT("widgetTree"), SerializeWidgetNode(WidgetBP->WidgetTree->RootWidget));
		}
	}

	return BpObj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeWidgetNode(UWidget* Widget)
{
	TSharedPtr<FJsonObject> NodeObj = MakeShared<FJsonObject>();
	if (!Widget)
	{
		return NodeObj;
	}

	NodeObj->SetStringField(TEXT("name"), Widget->GetName());
	NodeObj->SetStringField(TEXT("class"), Widget->GetClass()->GetPathName());
	NodeObj->SetBoolField(TEXT("isVariable"), Widget->bIsVariable);
	if (const UEnum* VisEnum = StaticEnum<ESlateVisibility>())
	{
		NodeObj->SetStringField(TEXT("visibility"), VisEnum->GetNameStringByValue(static_cast<int64>(Widget->GetVisibility())));
	}

	if (Widget->Slot)
	{
		NodeObj->SetStringField(TEXT("slotClass"), Widget->Slot->GetClass()->GetName());
		if (const UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Widget->Slot))
		{
			TSharedPtr<FJsonObject> SlotObj = MakeShared<FJsonObject>();
			const FAnchorData Layout = CanvasSlot->GetLayout();

			TSharedPtr<FJsonObject> AnchorsObj = MakeShared<FJsonObject>();
			AnchorsObj->SetNumberField(TEXT("minX"), Layout.Anchors.Minimum.X);
			AnchorsObj->SetNumberField(TEXT("minY"), Layout.Anchors.Minimum.Y);
			AnchorsObj->SetNumberField(TEXT("maxX"), Layout.Anchors.Maximum.X);
			AnchorsObj->SetNumberField(TEXT("maxY"), Layout.Anchors.Maximum.Y);
			SlotObj->SetObjectField(TEXT("anchors"), AnchorsObj);

			TSharedPtr<FJsonObject> PosObj = MakeShared<FJsonObject>();
			PosObj->SetNumberField(TEXT("x"), CanvasSlot->GetPosition().X);
			PosObj->SetNumberField(TEXT("y"), CanvasSlot->GetPosition().Y);
			SlotObj->SetObjectField(TEXT("position"), PosObj);

			TSharedPtr<FJsonObject> SizeObj = MakeShared<FJsonObject>();
			SizeObj->SetNumberField(TEXT("x"), CanvasSlot->GetSize().X);
			SizeObj->SetNumberField(TEXT("y"), CanvasSlot->GetSize().Y);
			SlotObj->SetObjectField(TEXT("size"), SizeObj);

			TSharedPtr<FJsonObject> AlignObj = MakeShared<FJsonObject>();
			AlignObj->SetNumberField(TEXT("x"), Layout.Alignment.X);
			AlignObj->SetNumberField(TEXT("y"), Layout.Alignment.Y);
			SlotObj->SetObjectField(TEXT("alignment"), AlignObj);

			SlotObj->SetBoolField(TEXT("autoSize"), CanvasSlot->GetAutoSize());
			SlotObj->SetNumberField(TEXT("zOrder"), CanvasSlot->GetZOrder());
			NodeObj->SetObjectField(TEXT("slotInfo"), SlotObj);
		}
		else if (const UVerticalBoxSlot* VBoxSlot = Cast<UVerticalBoxSlot>(Widget->Slot))
		{
			TSharedPtr<FJsonObject> SlotObj = MakeShared<FJsonObject>();
			SlotObj->SetObjectField(TEXT("padding"), UnrealMCPIndexerInternal::MakeMarginJson(VBoxSlot->GetPadding()));
			SlotObj->SetStringField(TEXT("horizontalAlignment"), UnrealMCPIndexerInternal::HAlignToString(VBoxSlot->GetHorizontalAlignment()));
			SlotObj->SetStringField(TEXT("verticalAlignment"), UnrealMCPIndexerInternal::VAlignToString(VBoxSlot->GetVerticalAlignment()));
			SlotObj->SetStringField(TEXT("sizeRule"), VBoxSlot->GetSize().SizeRule == ESlateSizeRule::Fill ? TEXT("Fill") : TEXT("Auto"));
			NodeObj->SetObjectField(TEXT("slotInfo"), SlotObj);
		}
		else if (const UHorizontalBoxSlot* HBoxSlot = Cast<UHorizontalBoxSlot>(Widget->Slot))
		{
			TSharedPtr<FJsonObject> SlotObj = MakeShared<FJsonObject>();
			SlotObj->SetObjectField(TEXT("padding"), UnrealMCPIndexerInternal::MakeMarginJson(HBoxSlot->GetPadding()));
			SlotObj->SetStringField(TEXT("horizontalAlignment"), UnrealMCPIndexerInternal::HAlignToString(HBoxSlot->GetHorizontalAlignment()));
			SlotObj->SetStringField(TEXT("verticalAlignment"), UnrealMCPIndexerInternal::VAlignToString(HBoxSlot->GetVerticalAlignment()));
			SlotObj->SetStringField(TEXT("sizeRule"), HBoxSlot->GetSize().SizeRule == ESlateSizeRule::Fill ? TEXT("Fill") : TEXT("Auto"));
			NodeObj->SetObjectField(TEXT("slotInfo"), SlotObj);
		}
		else if (const UOverlaySlot* OverlaySlot = Cast<UOverlaySlot>(Widget->Slot))
		{
			TSharedPtr<FJsonObject> SlotObj = MakeShared<FJsonObject>();
			SlotObj->SetObjectField(TEXT("padding"), UnrealMCPIndexerInternal::MakeMarginJson(OverlaySlot->GetPadding()));
			SlotObj->SetStringField(TEXT("horizontalAlignment"), UnrealMCPIndexerInternal::HAlignToString(OverlaySlot->GetHorizontalAlignment()));
			SlotObj->SetStringField(TEXT("verticalAlignment"), UnrealMCPIndexerInternal::VAlignToString(OverlaySlot->GetVerticalAlignment()));
			NodeObj->SetObjectField(TEXT("slotInfo"), SlotObj);
		}
		else if (const UBorderSlot* BorderSlot = Cast<UBorderSlot>(Widget->Slot))
		{
			TSharedPtr<FJsonObject> SlotObj = MakeShared<FJsonObject>();
			SlotObj->SetObjectField(TEXT("padding"), UnrealMCPIndexerInternal::MakeMarginJson(BorderSlot->GetPadding()));
			SlotObj->SetStringField(TEXT("horizontalAlignment"), UnrealMCPIndexerInternal::HAlignToString(BorderSlot->GetHorizontalAlignment()));
			SlotObj->SetStringField(TEXT("verticalAlignment"), UnrealMCPIndexerInternal::VAlignToString(BorderSlot->GetVerticalAlignment()));
			NodeObj->SetObjectField(TEXT("slotInfo"), SlotObj);
		}
		else if (const UUniformGridSlot* GridSlot = Cast<UUniformGridSlot>(Widget->Slot))
		{
			TSharedPtr<FJsonObject> SlotObj = MakeShared<FJsonObject>();
			SlotObj->SetNumberField(TEXT("row"), GridSlot->GetRow());
			SlotObj->SetNumberField(TEXT("column"), GridSlot->GetColumn());
			SlotObj->SetStringField(TEXT("horizontalAlignment"), UnrealMCPIndexerInternal::HAlignToString(GridSlot->GetHorizontalAlignment()));
			SlotObj->SetStringField(TEXT("verticalAlignment"), UnrealMCPIndexerInternal::VAlignToString(GridSlot->GetVerticalAlignment()));
			NodeObj->SetObjectField(TEXT("slotInfo"), SlotObj);
		}
	}

	if (const UPanelWidget* Panel = Cast<UPanelWidget>(Widget))
	{
		TArray<TSharedPtr<FJsonValue>> ChildrenArr;
		const int32 ChildCount = Panel->GetChildrenCount();
		for (int32 i = 0; i < ChildCount; ++i)
		{
			if (UWidget* Child = Panel->GetChildAt(i))
			{
				ChildrenArr.Add(MakeShared<FJsonValueObject>(SerializeWidgetNode(Child)));
			}
		}
		NodeObj->SetArrayField(TEXT("children"), ChildrenArr);
	}

	return NodeObj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeStruct(UScriptStruct* Struct)
{
	TSharedPtr<FJsonObject> StructObj = MakeShared<FJsonObject>();
	if (!Struct)
	{
		return StructObj;
	}

	StructObj->SetStringField(TEXT("structName"), Struct->GetName());
	StructObj->SetStringField(TEXT("structPath"), Struct->GetPathName());

	TArray<TSharedPtr<FJsonValue>> FieldsArr;
	for (TFieldIterator<FProperty> It(Struct); It; ++It)
	{
		const FProperty* Prop = *It;
		if (!Prop)
		{
			continue;
		}
		TSharedPtr<FJsonObject> FieldObj = MakeShared<FJsonObject>();
		FieldObj->SetStringField(TEXT("name"), Prop->GetName());
		FieldObj->SetStringField(TEXT("displayName"), Prop->GetAuthoredName());
		FieldObj->SetStringField(TEXT("cppType"), Prop->GetCPPType());
		FieldObj->SetStringField(TEXT("propertyClass"), Prop->GetClass()->GetName());
		FieldsArr.Add(MakeShared<FJsonValueObject>(FieldObj));
	}
	StructObj->SetArrayField(TEXT("fields"), FieldsArr);
	return StructObj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeDataTable(UDataTable* DataTable)
{
	TSharedPtr<FJsonObject> TableObj = MakeShared<FJsonObject>();
	if (!DataTable)
	{
		return TableObj;
	}

	if (const UScriptStruct* RowStruct = DataTable->GetRowStruct())
	{
		TableObj->SetObjectField(TEXT("rowStruct"), SerializeStruct(const_cast<UScriptStruct*>(RowStruct)));
	}

	const TArray<FName> RowNames = DataTable->GetRowNames();
	TableObj->SetNumberField(TEXT("rowCount"), RowNames.Num());

	TArray<TSharedPtr<FJsonValue>> NamesArr;
	const int32 MaxRows = FMath::Min(RowNames.Num(), 200);
	for (int32 i = 0; i < MaxRows; ++i)
	{
		NamesArr.Add(MakeShared<FJsonValueString>(RowNames[i].ToString()));
	}
	TableObj->SetArrayField(TEXT("rowNames"), NamesArr);
	return TableObj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeEdGraph(UEdGraph* Graph)
{
	TSharedPtr<FJsonObject> GraphObj = MakeShared<FJsonObject>();
	GraphObj->SetStringField(TEXT("name"), Graph->GetName());
	GraphObj->SetStringField(TEXT("graphGuid"), Graph->GraphGuid.ToString(EGuidFormats::DigitsWithHyphens));
	if (Graph->GetSchema())
	{
		GraphObj->SetStringField(TEXT("schemaClass"), Graph->GetSchema()->GetClass()->GetPathName());
	}

	TArray<TSharedPtr<FJsonValue>> NodesArr;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (!Node)
		{
			continue;
		}

		TSharedPtr<FJsonObject> NodeObj = MakeShared<FJsonObject>();
		NodeObj->SetStringField(TEXT("nodeGuid"), Node->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
		NodeObj->SetStringField(TEXT("title"), Node->GetNodeTitle(ENodeTitleType::FullTitle).ToString());
		NodeObj->SetStringField(TEXT("class"), Node->GetClass()->GetName());
		NodeObj->SetNumberField(TEXT("posX"), Node->NodePosX);
		NodeObj->SetNumberField(TEXT("posY"), Node->NodePosY);
		if (!Node->NodeComment.IsEmpty())
		{
			NodeObj->SetStringField(TEXT("comment"), Node->NodeComment);
		}

		TArray<TSharedPtr<FJsonValue>> PinsArr;
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin)
			{
				continue;
			}

			TSharedPtr<FJsonObject> PinObj = MakeShared<FJsonObject>();
			PinObj->SetStringField(TEXT("pinId"), Pin->PinId.ToString(EGuidFormats::DigitsWithHyphens));
			PinObj->SetStringField(TEXT("name"), Pin->PinName.ToString());
			PinObj->SetStringField(TEXT("direction"), UnrealMCPIndexerInternal::PinDirectionToString(Pin->Direction));
			PinObj->SetStringField(TEXT("category"), Pin->PinType.PinCategory.ToString());
			if (Pin->PinType.PinSubCategoryObject.IsValid())
			{
				PinObj->SetStringField(TEXT("subCategoryObject"), Pin->PinType.PinSubCategoryObject->GetName());
			}
			if (!Pin->DefaultValue.IsEmpty())
			{
				PinObj->SetStringField(TEXT("defaultValue"), Pin->DefaultValue);
			}
			if (Pin->DefaultObject)
			{
				PinObj->SetStringField(TEXT("defaultObject"), Pin->DefaultObject->GetPathName());
			}

			TArray<TSharedPtr<FJsonValue>> LinkedArr;
			for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
			{
				if (LinkedPin && LinkedPin->GetOwningNode())
				{
					TSharedPtr<FJsonObject> LinkObj = MakeShared<FJsonObject>();
					LinkObj->SetStringField(TEXT("nodeGuid"), LinkedPin->GetOwningNode()->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
					LinkObj->SetStringField(TEXT("pinName"), LinkedPin->PinName.ToString());
					LinkedArr.Add(MakeShared<FJsonValueObject>(LinkObj));
				}
			}
			PinObj->SetArrayField(TEXT("linkedTo"), LinkedArr);
			PinsArr.Add(MakeShared<FJsonValueObject>(PinObj));
		}

		NodeObj->SetArrayField(TEXT("pins"), PinsArr);
		NodesArr.Add(MakeShared<FJsonValueObject>(NodeObj));
	}

	GraphObj->SetNumberField(TEXT("nodeCount"), NodesArr.Num());
	GraphObj->SetArrayField(TEXT("nodes"), NodesArr);
	return GraphObj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeMaterial(UMaterial* Material)
{
	TSharedPtr<FJsonObject> MatObj = MakeShared<FJsonObject>();
	MatObj->SetNumberField(TEXT("materialDomain"), static_cast<int32>(Material->MaterialDomain));
	MatObj->SetNumberField(TEXT("blendMode"), static_cast<int32>(Material->BlendMode));
	MatObj->SetBoolField(TEXT("twoSided"), Material->IsTwoSided());

	TArray<TSharedPtr<FJsonValue>> ExprArr;
	for (UMaterialExpression* Expr : Material->GetExpressions())
	{
		if (!Expr)
		{
			continue;
		}

		TSharedPtr<FJsonObject> ExprObj = MakeShared<FJsonObject>();
		ExprObj->SetStringField(TEXT("nodeGuid"), Expr->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphens));
		ExprObj->SetStringField(TEXT("class"), Expr->GetClass()->GetName());
		ExprObj->SetStringField(TEXT("desc"), Expr->Desc);
		ExprObj->SetNumberField(TEXT("posX"), Expr->MaterialExpressionEditorX);
		ExprObj->SetNumberField(TEXT("posY"), Expr->MaterialExpressionEditorY);

		TArray<TSharedPtr<FJsonValue>> InputsArr;
		for (int32 InputIdx = 0; ; ++InputIdx)
		{
			FExpressionInput* Input = Expr->GetInput(InputIdx);
			if (!Input)
			{
				break;
			}

			TSharedPtr<FJsonObject> InObj = MakeShared<FJsonObject>();
			InObj->SetNumberField(TEXT("index"), InputIdx);
			InObj->SetStringField(TEXT("name"), Expr->GetInputName(InputIdx).ToString());
			if (Input->Expression)
			{
				InObj->SetStringField(TEXT("connectedExpressionGuid"),
					Input->Expression->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphens));
				InObj->SetStringField(TEXT("connectedExpressionClass"), Input->Expression->GetClass()->GetName());
				InObj->SetNumberField(TEXT("outputIndex"), Input->OutputIndex);
			}
			InputsArr.Add(MakeShared<FJsonValueObject>(InObj));
		}
		ExprObj->SetArrayField(TEXT("inputs"), InputsArr);

		TArray<TSharedPtr<FJsonValue>> OutputsArr;
		for (const FExpressionOutput& Output : Expr->GetOutputs())
		{
			TSharedPtr<FJsonObject> OutObj = MakeShared<FJsonObject>();
			OutObj->SetStringField(TEXT("name"), Output.OutputName.ToString());
			OutputsArr.Add(MakeShared<FJsonValueObject>(OutObj));
		}
		ExprObj->SetArrayField(TEXT("outputs"), OutputsArr);

		ExprArr.Add(MakeShared<FJsonValueObject>(ExprObj));
	}
	MatObj->SetArrayField(TEXT("expressions"), ExprArr);

	struct FMatPropEntry
	{
		EMaterialProperty Property;
		const TCHAR* Name;
	};
	static const FMatPropEntry RootProps[] = {
		{ MP_BaseColor, TEXT("BaseColor") },
		{ MP_Metallic, TEXT("Metallic") },
		{ MP_Specular, TEXT("Specular") },
		{ MP_Roughness, TEXT("Roughness") },
		{ MP_Normal, TEXT("Normal") },
		{ MP_EmissiveColor, TEXT("EmissiveColor") },
		{ MP_Opacity, TEXT("Opacity") },
		{ MP_OpacityMask, TEXT("OpacityMask") },
		{ MP_AmbientOcclusion, TEXT("AmbientOcclusion") },
	};

	TSharedPtr<FJsonObject> RootConnections = MakeShared<FJsonObject>();
	for (const FMatPropEntry& Entry : RootProps)
	{
		if (FExpressionInput* PropInput = Material->GetExpressionInputForProperty(Entry.Property))
		{
			if (PropInput->Expression)
			{
				TSharedPtr<FJsonObject> ConnObj = MakeShared<FJsonObject>();
				ConnObj->SetStringField(TEXT("expressionGuid"),
					PropInput->Expression->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphens));
				ConnObj->SetStringField(TEXT("expressionClass"), PropInput->Expression->GetClass()->GetName());
				ConnObj->SetNumberField(TEXT("outputIndex"), PropInput->OutputIndex);
				RootConnections->SetObjectField(Entry.Name, ConnObj);
			}
		}
	}
	MatObj->SetObjectField(TEXT("rootConnections"), RootConnections);

	return MatObj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeObjectProperties(UObject* Object, int32 MaxProperties)
{
	TSharedPtr<FJsonObject> PropsObj = MakeShared<FJsonObject>();
	if (!Object)
	{
		return PropsObj;
	}

	int32 Count = 0;
	for (TFieldIterator<FProperty> PropIt(Object->GetClass()); PropIt && Count < MaxProperties; ++PropIt)
	{
		FProperty* Prop = *PropIt;
		if (!Prop || !Prop->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible))
		{
			continue;
		}
		if (Prop->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated))
		{
			continue;
		}

		FString ExportedValue;
		const void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(Object);
		Prop->ExportTextItem_Direct(ExportedValue, ValuePtr, nullptr, Object, PPF_None);
		if (ExportedValue.Len() > 512)
		{
			ExportedValue = ExportedValue.Left(512) + TEXT("...");
		}
		PropsObj->SetStringField(Prop->GetName(), ExportedValue);
		++Count;
	}

	return PropsObj;
}

void FUnrealMCPIndexer::GatherPackageRelations(
	const FName PackageName,
	TArray<FString>& OutDependencies,
	TArray<FString>& OutReferencers)
{
	FAssetRegistryModule& AssetRegistryModule =
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

	TArray<FName> DepNames;
	AssetRegistry.GetDependencies(PackageName, DepNames, UE::AssetRegistry::EDependencyCategory::Package);
	for (const FName& Dep : DepNames)
	{
		OutDependencies.Add(Dep.ToString());
	}

	TArray<FName> RefNames;
	AssetRegistry.GetReferencers(PackageName, RefNames, UE::AssetRegistry::EDependencyCategory::Package);
	for (const FName& Ref : RefNames)
	{
		OutReferencers.Add(Ref.ToString());
	}
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeTransform(const FTransform& Transform)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetObjectField(TEXT("location"), SerializeVector(Transform.GetLocation()));
	Obj->SetObjectField(TEXT("rotation"), SerializeRotator(Transform.Rotator()));
	Obj->SetObjectField(TEXT("scale"), SerializeVector(Transform.GetScale3D()));
	return Obj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeVector(const FVector& Vec)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetNumberField(TEXT("x"), Vec.X);
	Obj->SetNumberField(TEXT("y"), Vec.Y);
	Obj->SetNumberField(TEXT("z"), Vec.Z);
	return Obj;
}

TSharedPtr<FJsonObject> FUnrealMCPIndexer::SerializeRotator(const FRotator& Rot)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetNumberField(TEXT("pitch"), Rot.Pitch);
	Obj->SetNumberField(TEXT("yaw"), Rot.Yaw);
	Obj->SetNumberField(TEXT("roll"), Rot.Roll);
	return Obj;
}
