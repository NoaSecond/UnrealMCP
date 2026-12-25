// Copyright Epic Games, Inc. All Rights Reserved.

#include "UnrealMCPToolExecutor.h"

#include "AssetRegistry/ARFilter.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Blueprint/WidgetTree.h"
#include "Components/BorderSlot.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/OverlaySlot.h"
#include "Components/PanelWidget.h"
#include "Components/UniformGridSlot.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/Widget.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraph/EdGraphSchema.h"
#include "EdGraphNode_Comment.h"
#include "EdGraphSchema_K2.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/DataTable.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "GameFramework/Actor.h"
#include "IPythonScriptPlugin.h"
#include "K2Node_AddDelegate.h"
#include "K2Node_BreakStruct.h"
#include "K2Node_CallArrayFunction.h"
#include "K2Node_CallDelegate.h"
#include "K2Node_CallFunction.h"
#include "K2Node_ClearDelegate.h"
#include "K2Node_ConstructObjectFromClass.h"
#include "K2Node_CreateDelegate.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_EditablePinBase.h"
#include "K2Node_Event.h"
#include "K2Node_GetDataTableRow.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_Knot.h"
#include "K2Node_MacroInstance.h"
#include "K2Node_MakeStruct.h"
#include "K2Node_RemoveDelegate.h"
#include "K2Node_Select.h"
#include "K2Node_Self.h"
#include "K2Node_SpawnActorFromClass.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "Kismet/KismetArrayLibrary.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "PythonScriptTypes.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"
#include "UnrealMCPIndexer.h"
#include "UnrealMCPSettings.h"
#include "WidgetBlueprint.h"

namespace UnrealMCPToolHelpers
{
	TSharedPtr<FJsonObject> MakePropertySchema(const FString& Type, const FString& Description)
	{
		TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("type"), Type);
		Obj->SetStringField(TEXT("description"), Description);
		return Obj;
	}

	TSharedPtr<FJsonObject> MakeToolSchema(
		const FString& Name,
		const FString& Description,
		const TSharedPtr<FJsonObject>& Properties,
		const TArray<FString>& Required = {})
	{
		TSharedPtr<FJsonObject> InputSchema = MakeShared<FJsonObject>();
		InputSchema->SetStringField(TEXT("type"), TEXT("object"));
		InputSchema->SetObjectField(TEXT("properties"), Properties);

		if (Required.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> ReqArr;
			for (const FString& Req : Required)
			{
				ReqArr.Add(MakeShared<FJsonValueString>(Req));
			}
			InputSchema->SetArrayField(TEXT("required"), ReqArr);
		}

		TSharedPtr<FJsonObject> Tool = MakeShared<FJsonObject>();
		Tool->SetStringField(TEXT("name"), Name);
		Tool->SetStringField(TEXT("description"), Description);
		Tool->SetObjectField(TEXT("inputSchema"), InputSchema);
		return Tool;
	}

	FMCPToolResult MakeToolError(const FString& Message)
	{
		FMCPToolResult Res;
		Res.bSuccess = false;
		Res.ErrorMessage = Message;
		return Res;
	}

	FMCPToolResult MakeToolSuccess(const TSharedPtr<FJsonObject>& Payload)
	{
		FMCPToolResult Res;
		Res.bSuccess = true;
		Res.Payload = Payload ? Payload : MakeShared<FJsonObject>();
		return Res;
	}

	bool TryGetVectorField(const TSharedPtr<FJsonObject>& Obj, const FString& FieldName, FVector& OutVec)
	{
		if (!Obj.IsValid() || !Obj->HasTypedField<EJson::Object>(FieldName))
		{
			return false;
		}
		const TSharedPtr<FJsonObject> VecObj = Obj->GetObjectField(FieldName);
		OutVec.X = VecObj->HasField(TEXT("x")) ? VecObj->GetNumberField(TEXT("x")) : OutVec.X;
		OutVec.Y = VecObj->HasField(TEXT("y")) ? VecObj->GetNumberField(TEXT("y")) : OutVec.Y;
		OutVec.Z = VecObj->HasField(TEXT("z")) ? VecObj->GetNumberField(TEXT("z")) : OutVec.Z;
		return true;
	}

	bool TryGetRotatorField(const TSharedPtr<FJsonObject>& Obj, const FString& FieldName, FRotator& OutRot)
	{
		if (!Obj.IsValid() || !Obj->HasTypedField<EJson::Object>(FieldName))
		{
			return false;
		}
		const TSharedPtr<FJsonObject> RotObj = Obj->GetObjectField(FieldName);
		OutRot.Pitch = RotObj->HasField(TEXT("pitch")) ? RotObj->GetNumberField(TEXT("pitch")) : OutRot.Pitch;
		OutRot.Yaw = RotObj->HasField(TEXT("yaw")) ? RotObj->GetNumberField(TEXT("yaw")) : OutRot.Yaw;
		OutRot.Roll = RotObj->HasField(TEXT("roll")) ? RotObj->GetNumberField(TEXT("roll")) : OutRot.Roll;
		return true;
	}

	AActor* FindActorByNameOrLabel(UWorld* World, const FString& NameOrLabel)
	{
		if (!World || NameOrLabel.IsEmpty())
		{
			return nullptr;
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* Actor = *It;
			if (!IsValid(Actor))
			{
				continue;
			}
			if (Actor->GetName().Equals(NameOrLabel, ESearchCase::IgnoreCase) ||
				Actor->GetActorLabel().Equals(NameOrLabel, ESearchCase::IgnoreCase))
			{
				return Actor;
			}
		}
		return nullptr;
	}

	UClass* ResolveActorClass(const FString& ClassIdentifier)
	{
		if (ClassIdentifier.IsEmpty())
		{
			return nullptr;
		}
		if (UClass* Found = UClass::TryFindTypeSlow<UClass>(ClassIdentifier))
		{
			return Found->IsChildOf(AActor::StaticClass()) ? Found : nullptr;
		}
		if (UClass* Loaded = LoadClass<AActor>(nullptr, *ClassIdentifier))
		{
			return Loaded;
		}
		// Try common /Script/Engine prefix when caller passes short name like "PointLight"
		const FString EnginePath = FString::Printf(TEXT("/Script/Engine.%s"), *ClassIdentifier);
		return LoadClass<AActor>(nullptr, *EnginePath);
	}

	UClass* ResolveAnyClass(const FString& ClassIdentifier)
	{
		if (ClassIdentifier.IsEmpty())
		{
			return nullptr;
		}
		if (UClass* Found = UClass::TryFindTypeSlow<UClass>(ClassIdentifier))
		{
			return Found;
		}
		return LoadClass<UObject>(nullptr, *ClassIdentifier);
	}

	UClass* ResolveWidgetClass(const FString& ClassIdentifier)
	{
		if (ClassIdentifier.IsEmpty())
		{
			return nullptr;
		}
		if (UClass* Found = UClass::TryFindTypeSlow<UClass>(ClassIdentifier))
		{
			return Found->IsChildOf(UWidget::StaticClass()) ? Found : nullptr;
		}
		if (UClass* Loaded = LoadClass<UWidget>(nullptr, *ClassIdentifier))
		{
			return Loaded;
		}
		const FString UmgPath = FString::Printf(TEXT("/Script/UMG.%s"), *ClassIdentifier);
		return LoadClass<UWidget>(nullptr, *UmgPath);
	}

	void ApplyObjectProperties(UObject* TargetObj, const TSharedPtr<FJsonObject>& PropsObj, TArray<FString>& OutApplied, TArray<FString>& OutErrors)
	{
		if (!TargetObj || !PropsObj.IsValid())
		{
			return;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : PropsObj->Values)
		{
			FProperty* Prop = TargetObj->GetClass()->FindPropertyByName(FName(*Pair.Key));
			if (!Prop)
			{
				OutErrors.Add(FString::Printf(TEXT("Property '%s' not found on %s."), *Pair.Key, *TargetObj->GetClass()->GetName()));
				continue;
			}

			FString TextValue;
			if (!Pair.Value->TryGetString(TextValue))
			{
				double NumVal = 0.0;
				bool BoolVal = false;
				if (Pair.Value->TryGetNumber(NumVal))
				{
					TextValue = FString::SanitizeFloat(NumVal);
				}
				else if (Pair.Value->TryGetBool(BoolVal))
				{
					TextValue = BoolVal ? TEXT("True") : TEXT("False");
				}
			}

			TargetObj->PreEditChange(Prop);
			void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(TargetObj);
			if (Prop->ImportText_Direct(*TextValue, ValuePtr, TargetObj, PPF_None))
			{
				FPropertyChangedEvent ChangedEvent(Prop);
				TargetObj->PostEditChangeProperty(ChangedEvent);
				OutApplied.Add(Pair.Key);
			}
			else
			{
				OutErrors.Add(FString::Printf(TEXT("Failed to import value '%s' into property '%s'."), *TextValue, *Pair.Key));
			}
		}
	}

	void ApplyCanvasSlotProperties(UCanvasPanelSlot* CanvasSlot, const TSharedPtr<FJsonObject>& SlotObj)
	{
		if (!CanvasSlot || !SlotObj.IsValid())
		{
			return;
		}
		CanvasSlot->Modify();

		if (SlotObj->HasTypedField<EJson::Object>(TEXT("anchors")))
		{
			const TSharedPtr<FJsonObject> A = SlotObj->GetObjectField(TEXT("anchors"));
			FAnchors Anchors = CanvasSlot->GetAnchors();
			if (A->HasField(TEXT("minX"))) Anchors.Minimum.X = A->GetNumberField(TEXT("minX"));
			if (A->HasField(TEXT("minY"))) Anchors.Minimum.Y = A->GetNumberField(TEXT("minY"));
			if (A->HasField(TEXT("maxX"))) Anchors.Maximum.X = A->GetNumberField(TEXT("maxX"));
			if (A->HasField(TEXT("maxY"))) Anchors.Maximum.Y = A->GetNumberField(TEXT("maxY"));
			CanvasSlot->SetAnchors(Anchors);
		}
		if (SlotObj->HasTypedField<EJson::Object>(TEXT("position")))
		{
			const TSharedPtr<FJsonObject> P = SlotObj->GetObjectField(TEXT("position"));
			FVector2D Pos = CanvasSlot->GetPosition();
			if (P->HasField(TEXT("x"))) Pos.X = P->GetNumberField(TEXT("x"));
			if (P->HasField(TEXT("y"))) Pos.Y = P->GetNumberField(TEXT("y"));
			CanvasSlot->SetPosition(Pos);
		}
		if (SlotObj->HasTypedField<EJson::Object>(TEXT("size")))
		{
			const TSharedPtr<FJsonObject> S = SlotObj->GetObjectField(TEXT("size"));
			FVector2D Size = CanvasSlot->GetSize();
			if (S->HasField(TEXT("x"))) Size.X = S->GetNumberField(TEXT("x"));
			if (S->HasField(TEXT("y"))) Size.Y = S->GetNumberField(TEXT("y"));
			CanvasSlot->SetSize(Size);
		}
		if (SlotObj->HasTypedField<EJson::Object>(TEXT("alignment")))
		{
			const TSharedPtr<FJsonObject> Al = SlotObj->GetObjectField(TEXT("alignment"));
			FVector2D Align = CanvasSlot->GetAlignment();
			if (Al->HasField(TEXT("x"))) Align.X = Al->GetNumberField(TEXT("x"));
			if (Al->HasField(TEXT("y"))) Align.Y = Al->GetNumberField(TEXT("y"));
			CanvasSlot->SetAlignment(Align);
		}
		bool bAutoSize = false;
		if (SlotObj->TryGetBoolField(TEXT("autoSize"), bAutoSize))
		{
			CanvasSlot->SetAutoSize(bAutoSize);
		}
		double ZOrder = 0.0;
		if (SlotObj->TryGetNumberField(TEXT("zOrder"), ZOrder))
		{
			CanvasSlot->SetZOrder(static_cast<int32>(ZOrder));
		}
	}

	bool ParseHAlign(const FString& Str, EHorizontalAlignment& OutAlign)
	{
		if (Str.Equals(TEXT("Left"), ESearchCase::IgnoreCase)) { OutAlign = HAlign_Left; return true; }
		if (Str.Equals(TEXT("Center"), ESearchCase::IgnoreCase)) { OutAlign = HAlign_Center; return true; }
		if (Str.Equals(TEXT("Right"), ESearchCase::IgnoreCase)) { OutAlign = HAlign_Right; return true; }
		if (Str.Equals(TEXT("Fill"), ESearchCase::IgnoreCase)) { OutAlign = HAlign_Fill; return true; }
		return false;
	}

	bool ParseVAlign(const FString& Str, EVerticalAlignment& OutAlign)
	{
		if (Str.Equals(TEXT("Top"), ESearchCase::IgnoreCase)) { OutAlign = VAlign_Top; return true; }
		if (Str.Equals(TEXT("Center"), ESearchCase::IgnoreCase)) { OutAlign = VAlign_Center; return true; }
		if (Str.Equals(TEXT("Bottom"), ESearchCase::IgnoreCase)) { OutAlign = VAlign_Bottom; return true; }
		if (Str.Equals(TEXT("Fill"), ESearchCase::IgnoreCase)) { OutAlign = VAlign_Fill; return true; }
		return false;
	}

	FMargin ParseMargin(const TSharedPtr<FJsonObject>& PadObj, const FMargin& Current)
	{
		FMargin M = Current;
		if (PadObj->HasField(TEXT("left"))) M.Left = PadObj->GetNumberField(TEXT("left"));
		if (PadObj->HasField(TEXT("top"))) M.Top = PadObj->GetNumberField(TEXT("top"));
		if (PadObj->HasField(TEXT("right"))) M.Right = PadObj->GetNumberField(TEXT("right"));
		if (PadObj->HasField(TEXT("bottom"))) M.Bottom = PadObj->GetNumberField(TEXT("bottom"));
		return M;
	}

	void ApplyWidgetSlotProperties(UPanelSlot* Slot, const TSharedPtr<FJsonObject>& SlotObj)
	{
		if (!Slot || !SlotObj.IsValid())
		{
			return;
		}
		if (UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Slot))
		{
			ApplyCanvasSlotProperties(CanvasSlot, SlotObj);
			return;
		}

		Slot->Modify();
		FString HAlignStr, VAlignStr, SizeRuleStr;
		EHorizontalAlignment HAlign = HAlign_Fill;
		EVerticalAlignment VAlign = VAlign_Fill;

		if (UVerticalBoxSlot* VBoxSlot = Cast<UVerticalBoxSlot>(Slot))
		{
			if (SlotObj->HasTypedField<EJson::Object>(TEXT("padding")))
			{
				VBoxSlot->SetPadding(ParseMargin(SlotObj->GetObjectField(TEXT("padding")), VBoxSlot->GetPadding()));
			}
			if (SlotObj->TryGetStringField(TEXT("horizontalAlignment"), HAlignStr) && ParseHAlign(HAlignStr, HAlign))
			{
				VBoxSlot->SetHorizontalAlignment(HAlign);
			}
			if (SlotObj->TryGetStringField(TEXT("verticalAlignment"), VAlignStr) && ParseVAlign(VAlignStr, VAlign))
			{
				VBoxSlot->SetVerticalAlignment(VAlign);
			}
			if (SlotObj->TryGetStringField(TEXT("sizeRule"), SizeRuleStr))
			{
				FSlateChildSize Size = VBoxSlot->GetSize();
				Size.SizeRule = SizeRuleStr.Equals(TEXT("Fill"), ESearchCase::IgnoreCase) ? ESlateSizeRule::Fill : ESlateSizeRule::Automatic;
				VBoxSlot->SetSize(Size);
			}
		}
		else if (UHorizontalBoxSlot* HBoxSlot = Cast<UHorizontalBoxSlot>(Slot))
		{
			if (SlotObj->HasTypedField<EJson::Object>(TEXT("padding")))
			{
				HBoxSlot->SetPadding(ParseMargin(SlotObj->GetObjectField(TEXT("padding")), HBoxSlot->GetPadding()));
			}
			if (SlotObj->TryGetStringField(TEXT("horizontalAlignment"), HAlignStr) && ParseHAlign(HAlignStr, HAlign))
			{
				HBoxSlot->SetHorizontalAlignment(HAlign);
			}
			if (SlotObj->TryGetStringField(TEXT("verticalAlignment"), VAlignStr) && ParseVAlign(VAlignStr, VAlign))
			{
				HBoxSlot->SetVerticalAlignment(VAlign);
			}
			if (SlotObj->TryGetStringField(TEXT("sizeRule"), SizeRuleStr))
			{
				FSlateChildSize Size = HBoxSlot->GetSize();
				Size.SizeRule = SizeRuleStr.Equals(TEXT("Fill"), ESearchCase::IgnoreCase) ? ESlateSizeRule::Fill : ESlateSizeRule::Automatic;
				HBoxSlot->SetSize(Size);
			}
		}
		else if (UOverlaySlot* OverlaySlot = Cast<UOverlaySlot>(Slot))
		{
			if (SlotObj->HasTypedField<EJson::Object>(TEXT("padding")))
			{
				OverlaySlot->SetPadding(ParseMargin(SlotObj->GetObjectField(TEXT("padding")), OverlaySlot->GetPadding()));
			}
			if (SlotObj->TryGetStringField(TEXT("horizontalAlignment"), HAlignStr) && ParseHAlign(HAlignStr, HAlign))
			{
				OverlaySlot->SetHorizontalAlignment(HAlign);
			}
			if (SlotObj->TryGetStringField(TEXT("verticalAlignment"), VAlignStr) && ParseVAlign(VAlignStr, VAlign))
			{
				OverlaySlot->SetVerticalAlignment(VAlign);
			}
		}
		else if (UBorderSlot* BorderSlot = Cast<UBorderSlot>(Slot))
		{
			if (SlotObj->HasTypedField<EJson::Object>(TEXT("padding")))
			{
				BorderSlot->SetPadding(ParseMargin(SlotObj->GetObjectField(TEXT("padding")), BorderSlot->GetPadding()));
			}
			if (SlotObj->TryGetStringField(TEXT("horizontalAlignment"), HAlignStr) && ParseHAlign(HAlignStr, HAlign))
			{
				BorderSlot->SetHorizontalAlignment(HAlign);
			}
			if (SlotObj->TryGetStringField(TEXT("verticalAlignment"), VAlignStr) && ParseVAlign(VAlignStr, VAlign))
			{
				BorderSlot->SetVerticalAlignment(VAlign);
			}
		}
		else if (UUniformGridSlot* GridSlot = Cast<UUniformGridSlot>(Slot))
		{
			double Row = 0.0, Col = 0.0;
			if (SlotObj->TryGetNumberField(TEXT("row"), Row)) GridSlot->SetRow(static_cast<int32>(Row));
			if (SlotObj->TryGetNumberField(TEXT("column"), Col)) GridSlot->SetColumn(static_cast<int32>(Col));
			if (SlotObj->TryGetStringField(TEXT("horizontalAlignment"), HAlignStr) && ParseHAlign(HAlignStr, HAlign))
			{
				GridSlot->SetHorizontalAlignment(HAlign);
			}
			if (SlotObj->TryGetStringField(TEXT("verticalAlignment"), VAlignStr) && ParseVAlign(VAlignStr, VAlign))
			{
				GridSlot->SetVerticalAlignment(VAlign);
			}
		}
	}

	void AppendBlueprintCompileReport(UBlueprint* Blueprint, TSharedPtr<FJsonObject>& Payload)
	{
		if (!Blueprint || !Payload.IsValid())
		{
			return;
		}
		FString StatusStr = TEXT("Unknown");
		switch (Blueprint->Status)
		{
		case BS_Unknown: StatusStr = TEXT("Unknown"); break;
		case BS_Dirty: StatusStr = TEXT("Dirty"); break;
		case BS_Error: StatusStr = TEXT("Error"); break;
		case BS_UpToDate: StatusStr = TEXT("UpToDate"); break;
		case BS_BeingCreated: StatusStr = TEXT("BeingCreated"); break;
		case BS_UpToDateWithWarnings: StatusStr = TEXT("UpToDateWithWarnings"); break;
		default: break;
		}
		Payload->SetStringField(TEXT("compileStatus"), StatusStr);

		TArray<TSharedPtr<FJsonValue>> ErrorsArr;
		TArray<UEdGraph*> AllGraphs;
		Blueprint->GetAllGraphs(AllGraphs);
		for (UEdGraph* BpGraph : AllGraphs)
		{
			if (!BpGraph) continue;
			for (UEdGraphNode* BpNode : BpGraph->Nodes)
			{
				if (BpNode && BpNode->bHasCompilerMessage)
				{
					ErrorsArr.Add(MakeShared<FJsonValueString>(
						FString::Printf(TEXT("[%s] %s: %s"), *BpGraph->GetName(), *BpNode->GetName(), *BpNode->ErrorMsg)));
				}
			}
		}
		Payload->SetArrayField(TEXT("compileErrors"), ErrorsArr);
	}

	bool BuildPinTypeFromJson(
		const FString& Category,
		const FString& SubCategoryObjectPath,
		bool bIsArray,
		FEdGraphPinType& OutType,
		FString& OutError)
	{
		OutType = FEdGraphPinType();
		if (bIsArray)
		{
			OutType.ContainerType = EPinContainerType::Array;
		}

		if (Category.Equals(TEXT("bool"), ESearchCase::IgnoreCase)) { OutType.PinCategory = UEdGraphSchema_K2::PC_Boolean; return true; }
		if (Category.Equals(TEXT("int"), ESearchCase::IgnoreCase)) { OutType.PinCategory = UEdGraphSchema_K2::PC_Int; return true; }
		if (Category.Equals(TEXT("int64"), ESearchCase::IgnoreCase)) { OutType.PinCategory = UEdGraphSchema_K2::PC_Int64; return true; }
		if (Category.Equals(TEXT("real"), ESearchCase::IgnoreCase) || Category.Equals(TEXT("float"), ESearchCase::IgnoreCase) || Category.Equals(TEXT("double"), ESearchCase::IgnoreCase))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Real;
			OutType.PinSubCategory = UEdGraphSchema_K2::PC_Double;
			return true;
		}
		if (Category.Equals(TEXT("string"), ESearchCase::IgnoreCase)) { OutType.PinCategory = UEdGraphSchema_K2::PC_String; return true; }
		if (Category.Equals(TEXT("text"), ESearchCase::IgnoreCase)) { OutType.PinCategory = UEdGraphSchema_K2::PC_Text; return true; }
		if (Category.Equals(TEXT("name"), ESearchCase::IgnoreCase)) { OutType.PinCategory = UEdGraphSchema_K2::PC_Name; return true; }
		if (Category.Equals(TEXT("object"), ESearchCase::IgnoreCase) || Category.Equals(TEXT("class"), ESearchCase::IgnoreCase))
		{
			OutType.PinCategory = Category.Equals(TEXT("class"), ESearchCase::IgnoreCase) ? UEdGraphSchema_K2::PC_Class : UEdGraphSchema_K2::PC_Object;
			if (!SubCategoryObjectPath.IsEmpty())
			{
				UClass* ObjClass = ResolveAnyClass(SubCategoryObjectPath);
				if (!ObjClass)
				{
					OutError = FString::Printf(TEXT("Failed to resolve class '%s'."), *SubCategoryObjectPath);
					return false;
				}
				OutType.PinSubCategoryObject = ObjClass;
			}
			return true;
		}
		if (Category.Equals(TEXT("struct"), ESearchCase::IgnoreCase))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Struct;
			UScriptStruct* Struct = Cast<UScriptStruct>(StaticLoadObject(UScriptStruct::StaticClass(), nullptr, *SubCategoryObjectPath));
			if (!Struct)
			{
				OutError = FString::Printf(TEXT("Failed to load struct '%s'."), *SubCategoryObjectPath);
				return false;
			}
			OutType.PinSubCategoryObject = Struct;
			return true;
		}
		if (Category.Equals(TEXT("byte"), ESearchCase::IgnoreCase) || Category.Equals(TEXT("enum"), ESearchCase::IgnoreCase))
		{
			OutType.PinCategory = UEdGraphSchema_K2::PC_Byte;
			if (!SubCategoryObjectPath.IsEmpty())
			{
				UEnum* EnumObj = Cast<UEnum>(StaticLoadObject(UEnum::StaticClass(), nullptr, *SubCategoryObjectPath));
				if (!EnumObj)
				{
					OutError = FString::Printf(TEXT("Failed to load enum '%s'."), *SubCategoryObjectPath);
					return false;
				}
				OutType.PinSubCategoryObject = EnumObj;
			}
			return true;
		}

		OutError = FString::Printf(TEXT("Unsupported pin_category '%s'."), *Category);
		return false;
	}

	UEdGraph* FindBlueprintGraph(UBlueprint* Blueprint, const FString& GraphName)
	{
		if (!Blueprint)
		{
			return nullptr;
		}
		auto SearchArray = [&GraphName](const TArray<UEdGraph*>& Graphs) -> UEdGraph*
		{
			for (UEdGraph* Graph : Graphs)
			{
				if (Graph && (GraphName.IsEmpty() || Graph->GetName().Equals(GraphName, ESearchCase::IgnoreCase)))
				{
					return Graph;
				}
			}
			return nullptr;
		};

		if (UEdGraph* G = SearchArray(Blueprint->UbergraphPages)) return G;
		if (UEdGraph* G = SearchArray(Blueprint->FunctionGraphs)) return G;
		if (UEdGraph* G = SearchArray(Blueprint->MacroGraphs)) return G;
		return nullptr;
	}

	UEdGraphNode* FindGraphNodeByGuid(UEdGraph* Graph, const FString& GuidString)
	{
		FGuid TargetGuid;
		if (!Graph || !FGuid::Parse(GuidString, TargetGuid))
		{
			return nullptr;
		}
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (Node && Node->NodeGuid == TargetGuid)
			{
				return Node;
			}
		}
		return nullptr;
	}

	UEdGraphPin* FindPinByName(UEdGraphNode* Node, const FString& PinName, EEdGraphPinDirection OptionalDir = EGPD_MAX)
	{
		if (!Node)
		{
			return nullptr;
		}
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin)
			{
				continue;
			}
			if (OptionalDir != EGPD_MAX && Pin->Direction != OptionalDir)
			{
				continue;
			}
			if (Pin->PinName.ToString().Equals(PinName, ESearchCase::IgnoreCase))
			{
				return Pin;
			}
		}
		return nullptr;
	}

	UMaterialExpression* FindMaterialExpressionByGuid(UMaterial* Material, const FString& GuidString)
	{
		FGuid TargetGuid;
		if (!Material || !FGuid::Parse(GuidString, TargetGuid))
		{
			return nullptr;
		}
		for (UMaterialExpression* Expr : Material->GetExpressions())
		{
			if (Expr && Expr->MaterialExpressionGuid == TargetGuid)
			{
				return Expr;
			}
		}
		return nullptr;
	}

	bool ParseMaterialProperty(const FString& Name, EMaterialProperty& OutProp)
	{
		if (Name.Equals(TEXT("BaseColor"), ESearchCase::IgnoreCase)) { OutProp = MP_BaseColor; return true; }
		if (Name.Equals(TEXT("Metallic"), ESearchCase::IgnoreCase)) { OutProp = MP_Metallic; return true; }
		if (Name.Equals(TEXT("Specular"), ESearchCase::IgnoreCase)) { OutProp = MP_Specular; return true; }
		if (Name.Equals(TEXT("Roughness"), ESearchCase::IgnoreCase)) { OutProp = MP_Roughness; return true; }
		if (Name.Equals(TEXT("Normal"), ESearchCase::IgnoreCase)) { OutProp = MP_Normal; return true; }
		if (Name.Equals(TEXT("EmissiveColor"), ESearchCase::IgnoreCase)) { OutProp = MP_EmissiveColor; return true; }
		if (Name.Equals(TEXT("Opacity"), ESearchCase::IgnoreCase)) { OutProp = MP_Opacity; return true; }
		if (Name.Equals(TEXT("OpacityMask"), ESearchCase::IgnoreCase)) { OutProp = MP_OpacityMask; return true; }
		if (Name.Equals(TEXT("AmbientOcclusion"), ESearchCase::IgnoreCase)) { OutProp = MP_AmbientOcclusion; return true; }
		return false;
	}

	UClass* ResolveMaterialExpressionClass(const FString& NodeType)
	{
		if (UClass* Direct = UClass::TryFindTypeSlow<UClass>(NodeType))
		{
			return Direct->IsChildOf(UMaterialExpression::StaticClass()) ? Direct : nullptr;
		}
		const FString Prefixed = NodeType.StartsWith(TEXT("MaterialExpression"))
			? NodeType
			: FString::Printf(TEXT("MaterialExpression%s"), *NodeType);
		const FString EnginePath = FString::Printf(TEXT("/Script/Engine.%s"), *Prefixed);
		return LoadClass<UMaterialExpression>(nullptr, *EnginePath);
	}
}

TArray<TSharedPtr<FJsonValue>> FUnrealMCPToolExecutor::GetToolDefinitions()
{
	using namespace UnrealMCPToolHelpers;
	TArray<TSharedPtr<FJsonValue>> Tools;

	// 1. get_scene_hierarchy
	{
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		Props->SetObjectField(TEXT("class_filter"), MakePropertySchema(TEXT("string"), TEXT("Optional substring filter on actor class name or path.")));
		Props->SetObjectField(TEXT("folder_filter"), MakePropertySchema(TEXT("string"), TEXT("Optional World Outliner folder prefix filter.")));
		Props->SetObjectField(TEXT("include_components"), MakePropertySchema(TEXT("boolean"), TEXT("Whether to serialize actor components (default true).")));
		Tools.Add(MakeShared<FJsonValueObject>(MakeToolSchema(
			TEXT("get_scene_hierarchy"),
			TEXT("Returns the semantic parent-child actor hierarchy of the current Unreal Editor level with transforms, classes, tags, bounds, and components."),
			Props)));
	}

	// 2. inspect_asset
	{
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		Props->SetObjectField(TEXT("asset_path"), MakePropertySchema(TEXT("string"), TEXT("Object or package path of the asset (e.g. /Game/Blueprints/BP_Player.BP_Player).")));
		Tools.Add(MakeShared<FJsonValueObject>(MakeToolSchema(
			TEXT("inspect_asset"),
			TEXT("Inspects an asset's metadata, dependencies, referencers, properties, and full Blueprint or Material node graph structure."),
			Props,
			{ TEXT("asset_path") })));
	}

	// 3. spawn_or_modify_actor
	{
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		Props->SetObjectField(TEXT("mode"), MakePropertySchema(TEXT("string"), TEXT("Operation mode: 'spawn', 'modify', or 'auto' (default 'auto').")));
		Props->SetObjectField(TEXT("actor_name"), MakePropertySchema(TEXT("string"), TEXT("Target actor name or label (required for 'modify', optional identifier for 'spawn').")));
		Props->SetObjectField(TEXT("actor_class"), MakePropertySchema(TEXT("string"), TEXT("Actor class name or path to spawn (e.g. 'PointLight', '/Script/Engine.StaticMeshActor', or Blueprint '_C' path).")));
		Props->SetObjectField(TEXT("label"), MakePropertySchema(TEXT("string"), TEXT("World Outliner display label.")));
		Props->SetObjectField(TEXT("folder_path"), MakePropertySchema(TEXT("string"), TEXT("World Outliner folder path.")));
		Props->SetObjectField(TEXT("parent_actor"), MakePropertySchema(TEXT("string"), TEXT("Optional parent actor name/label to attach to.")));
		Props->SetObjectField(TEXT("location"), MakePropertySchema(TEXT("object"), TEXT("World location {x, y, z}.")));
		Props->SetObjectField(TEXT("rotation"), MakePropertySchema(TEXT("object"), TEXT("World rotation {pitch, yaw, roll}.")));
		Props->SetObjectField(TEXT("scale"), MakePropertySchema(TEXT("object"), TEXT("World scale {x, y, z}.")));
		Props->SetObjectField(TEXT("tags"), MakePropertySchema(TEXT("array"), TEXT("Array of string tags to set on the actor.")));
		Props->SetObjectField(TEXT("properties"), MakePropertySchema(TEXT("object"), TEXT("Map of reflected UPROPERTY names to Unreal ImportText string values.")));
		Tools.Add(MakeShared<FJsonValueObject>(MakeToolSchema(
			TEXT("spawn_or_modify_actor"),
			TEXT("Spawns a new actor or modifies an existing actor's transform, attachment, tags, label, and reflected properties inside an Undo transaction."),
			Props)));
	}

	// 4. edit_graph_nodes
	{
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		Props->SetObjectField(TEXT("asset_path"), MakePropertySchema(TEXT("string"), TEXT("Path to a UBlueprint or UMaterial asset.")));
		Props->SetObjectField(TEXT("action"), MakePropertySchema(TEXT("string"), TEXT("Action: 'add_node', 'remove_node', 'connect_pins', 'disconnect_pins', 'break_all_links', 'move_node', 'set_pin_default', 'add_dispatcher', 'add_variable', 'remove_variable', 'add_function', or 'compile'.")));
		Props->SetObjectField(TEXT("graph_name"), MakePropertySchema(TEXT("string"), TEXT("Blueprint graph name (defaults to EventGraph if omitted).")));
		Props->SetObjectField(TEXT("node_type"), MakePropertySchema(TEXT("string"), TEXT("For add_node: Blueprint ('CallFunction', 'CallArrayFunction', 'CustomEvent', 'Branch', 'VariableGet', 'VariableSet', 'Comment', 'GetDataTableRow', 'BreakStruct', 'MakeStruct', 'DynamicCast', 'Self', 'Knot', 'Select', 'SpawnActorFromClass', 'AddDelegate', 'RemoveDelegate', 'ClearDelegate', 'CallDelegate', 'CreateDelegate', 'MacroInstance', 'CreateWidget', 'EnhancedInputAction') or Material expression class.")));
		Props->SetObjectField(TEXT("input_action"), MakePropertySchema(TEXT("string"), TEXT("For EnhancedInputAction: UInputAction asset path (e.g. '/Game/Inputs/Actions/Camp/IA_QuitSystem.IA_QuitSystem').")));
		Props->SetObjectField(TEXT("macro_name"), MakePropertySchema(TEXT("string"), TEXT("For MacroInstance: macro name (default 'ForEachLoop').")));
		Props->SetObjectField(TEXT("macro_blueprint"), MakePropertySchema(TEXT("string"), TEXT("Optional macro library Blueprint path (defaults to StandardMacros).")));
		Props->SetObjectField(TEXT("widget_class"), MakePropertySchema(TEXT("string"), TEXT("For CreateWidget: UUserWidget class path.")));
		Props->SetObjectField(TEXT("actor_class"), MakePropertySchema(TEXT("string"), TEXT("Optional actor class path for SpawnActorFromClass.")));
		Props->SetObjectField(TEXT("function_name"), MakePropertySchema(TEXT("string"), TEXT("For CallFunction, CallArrayFunction, CreateDelegate, or add_function.")));
		Props->SetObjectField(TEXT("function_owner"), MakePropertySchema(TEXT("string"), TEXT("Optional UClass path owning function_name.")));
		Props->SetObjectField(TEXT("target_class"), MakePropertySchema(TEXT("string"), TEXT("UClass path for DynamicCast or external VariableGet/VariableSet/Delegate nodes.")));
		Props->SetObjectField(TEXT("variable_name"), MakePropertySchema(TEXT("string"), TEXT("Variable name, CustomEvent name, or Delegate property name.")));
		Props->SetObjectField(TEXT("pin_category"), MakePropertySchema(TEXT("string"), TEXT("For add_variable: bool, int, int64, real, string, text, name, object, class, struct, or byte.")));
		Props->SetObjectField(TEXT("sub_category_object"), MakePropertySchema(TEXT("string"), TEXT("For add_variable object/class/struct/enum type path.")));
		Props->SetObjectField(TEXT("is_array"), MakePropertySchema(TEXT("boolean"), TEXT("For add_variable: create an array variable.")));
		Props->SetObjectField(TEXT("expose_on_spawn"), MakePropertySchema(TEXT("boolean"), TEXT("For add_variable: mark Expose on Spawn + Instance Editable.")));
		Props->SetObjectField(TEXT("instance_editable"), MakePropertySchema(TEXT("boolean"), TEXT("For add_variable: mark Instance Editable.")));
		Props->SetObjectField(TEXT("params"), MakePropertySchema(TEXT("array"), TEXT("Optional parameter definitions [{name, category, sub_category_object, is_array}] for CustomEvent.")));
		Props->SetObjectField(TEXT("data_table"), MakePropertySchema(TEXT("string"), TEXT("Optional UDataTable asset path for GetDataTableRow.")));
		Props->SetObjectField(TEXT("struct_path"), MakePropertySchema(TEXT("string"), TEXT("UScriptStruct path for BreakStruct / MakeStruct.")));
		Props->SetObjectField(TEXT("dispatcher_name"), MakePropertySchema(TEXT("string"), TEXT("Event Dispatcher name for add_dispatcher.")));
		Props->SetObjectField(TEXT("param_name"), MakePropertySchema(TEXT("string"), TEXT("Optional parameter name for add_dispatcher.")));
		Props->SetObjectField(TEXT("param_struct_path"), MakePropertySchema(TEXT("string"), TEXT("Optional UScriptStruct path for add_dispatcher parameter.")));
		Props->SetObjectField(TEXT("comment"), MakePropertySchema(TEXT("string"), TEXT("Comment text for Comment node or node comment.")));
		Props->SetObjectField(TEXT("pos_x"), MakePropertySchema(TEXT("number"), TEXT("Graph X coordinate.")));
		Props->SetObjectField(TEXT("pos_y"), MakePropertySchema(TEXT("number"), TEXT("Graph Y coordinate.")));
		Props->SetObjectField(TEXT("node_guid"), MakePropertySchema(TEXT("string"), TEXT("Target node GUID for remove_node, move_node, break_all_links, or set_pin_default.")));
		Props->SetObjectField(TEXT("pin_name"), MakePropertySchema(TEXT("string"), TEXT("Target pin name for set_pin_default or break_all_links.")));
		Props->SetObjectField(TEXT("default_value"), MakePropertySchema(TEXT("string"), TEXT("String default value for set_pin_default or add_variable.")));
		Props->SetObjectField(TEXT("default_object_path"), MakePropertySchema(TEXT("string"), TEXT("Optional UObject asset path for set_pin_default.")));
		Props->SetObjectField(TEXT("from_node_guid"), MakePropertySchema(TEXT("string"), TEXT("Source node GUID for connect_pins / disconnect_pins.")));
		Props->SetObjectField(TEXT("from_pin"), MakePropertySchema(TEXT("string"), TEXT("Source pin name (or Material output name).")));
		Props->SetObjectField(TEXT("to_node_guid"), MakePropertySchema(TEXT("string"), TEXT("Destination node GUID (or 'MaterialRoot' for Material properties).")));
		Props->SetObjectField(TEXT("to_pin"), MakePropertySchema(TEXT("string"), TEXT("Destination pin name (or Material root property like 'BaseColor', 'Roughness').")));
		Props->SetObjectField(TEXT("compile"), MakePropertySchema(TEXT("boolean"), TEXT("Compile Blueprint or recompile Material after editing (default true).")));
		Tools.Add(MakeShared<FJsonValueObject>(MakeToolSchema(
			TEXT("edit_graph_nodes"),
			TEXT("Adds, removes, configures, or wires nodes, variables, functions, and dispatchers inside a Blueprint or Material graph within an Undo transaction."),
			Props,
			{ TEXT("asset_path"), TEXT("action") })));
	}

	// 5. edit_widget_tree
	{
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		Props->SetObjectField(TEXT("asset_path"), MakePropertySchema(TEXT("string"), TEXT("Path to a UWidgetBlueprint asset.")));
		Props->SetObjectField(TEXT("action"), MakePropertySchema(TEXT("string"), TEXT("Action: 'add_widget', 'remove_widget', or 'set_widget_properties'.")));
		Props->SetObjectField(TEXT("widget_class"), MakePropertySchema(TEXT("string"), TEXT("Widget class name or path (e.g. 'TextBlock', 'Image', 'HorizontalBox', or WBP '_C' path).")));
		Props->SetObjectField(TEXT("widget_name"), MakePropertySchema(TEXT("string"), TEXT("Target widget name in the WidgetTree.")));
		Props->SetObjectField(TEXT("parent_name"), MakePropertySchema(TEXT("string"), TEXT("Optional parent panel widget name (defaults to RootWidget for add_widget).")));
		Props->SetObjectField(TEXT("is_variable"), MakePropertySchema(TEXT("boolean"), TEXT("Expose widget as a Blueprint variable (default true).")));
		Props->SetObjectField(TEXT("slot_properties"), MakePropertySchema(TEXT("object"), TEXT("Slot layout for CanvasPanelSlot (anchors, position, size, alignment, autoSize, zOrder), Box/Overlay/Border (padding, horizontalAlignment, verticalAlignment, sizeRule), or UniformGrid (row, column).")));
		Props->SetObjectField(TEXT("properties"), MakePropertySchema(TEXT("object"), TEXT("Map of reflected UWidget UPROPERTY names to ImportText string values (e.g. Text, Visibility, ColorAndOpacity).")));
		Props->SetObjectField(TEXT("compile"), MakePropertySchema(TEXT("boolean"), TEXT("Compile WidgetBlueprint after editing (default true).")));
		Tools.Add(MakeShared<FJsonValueObject>(MakeToolSchema(
			TEXT("edit_widget_tree"),
			TEXT("Adds, removes, or updates UMG widgets and slot properties inside a WidgetBlueprint's WidgetTree within an Undo transaction."),
			Props,
			{ TEXT("asset_path"), TEXT("action") })));
	}

	// 6. manage_asset
	{
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		Props->SetObjectField(TEXT("action"), MakePropertySchema(TEXT("string"), TEXT("Action: 'find', 'save', or 'compile'.")));
		Props->SetObjectField(TEXT("asset_path"), MakePropertySchema(TEXT("string"), TEXT("Target asset path for 'save' or 'compile'.")));
		Props->SetObjectField(TEXT("all_dirty"), MakePropertySchema(TEXT("boolean"), TEXT("For 'save': save all dirty map and content packages.")));
		Props->SetObjectField(TEXT("query"), MakePropertySchema(TEXT("string"), TEXT("For 'find': substring match on asset name.")));
		Props->SetObjectField(TEXT("path_prefix"), MakePropertySchema(TEXT("string"), TEXT("For 'find': root content path (default '/Game').")));
		Props->SetObjectField(TEXT("class_filter"), MakePropertySchema(TEXT("string"), TEXT("For 'find': optional substring filter on asset class.")));
		Props->SetObjectField(TEXT("limit"), MakePropertySchema(TEXT("number"), TEXT("For 'find': max results (default 100).")));
		Tools.Add(MakeShared<FJsonValueObject>(MakeToolSchema(
			TEXT("manage_asset"),
			TEXT("Searches Content Browser assets, compiles Blueprints/Materials with full error diagnostics, or saves dirty packages."),
			Props,
			{ TEXT("action") })));
	}

	// 7. execute_editor_command
	{
		TSharedPtr<FJsonObject> Props = MakeShared<FJsonObject>();
		Props->SetObjectField(TEXT("type"), MakePropertySchema(TEXT("string"), TEXT("Command type: 'console' or 'python'.")));
		Props->SetObjectField(TEXT("command"), MakePropertySchema(TEXT("string"), TEXT("Console command string or Python code to execute.")));
		Tools.Add(MakeShared<FJsonValueObject>(MakeToolSchema(
			TEXT("execute_editor_command"),
			TEXT("Executes an Unreal Editor console command or Python script in the editor environment (subject to UnrealMCPSettings permissions)."),
			Props,
			{ TEXT("type"), TEXT("command") })));
	}

	return Tools;
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteTool(const FString& ToolName, const TSharedPtr<FJsonObject>& Arguments)
{
	check(IsInGameThread());
	const TSharedPtr<FJsonObject> SafeArgs = Arguments.IsValid() ? Arguments : MakeShared<FJsonObject>();

	if (ToolName == TEXT("get_scene_hierarchy"))
	{
		return ExecuteGetSceneHierarchy(SafeArgs);
	}
	if (ToolName == TEXT("inspect_asset"))
	{
		return ExecuteInspectAsset(SafeArgs);
	}
	if (ToolName == TEXT("spawn_or_modify_actor"))
	{
		return ExecuteSpawnOrModifyActor(SafeArgs);
	}
	if (ToolName == TEXT("edit_graph_nodes"))
	{
		return ExecuteEditGraphNodes(SafeArgs);
	}
	if (ToolName == TEXT("edit_widget_tree"))
	{
		return ExecuteEditWidgetTree(SafeArgs);
	}
	if (ToolName == TEXT("manage_asset"))
	{
		return ExecuteManageAsset(SafeArgs);
	}
	if (ToolName == TEXT("execute_editor_command"))
	{
		return ExecuteEditorCommand(SafeArgs);
	}

	return UnrealMCPToolHelpers::MakeToolError(FString::Printf(TEXT("Unknown MCP tool: '%s'."), *ToolName));
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteGetSceneHierarchy(const TSharedPtr<FJsonObject>& Args)
{
	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World)
	{
		return UnrealMCPToolHelpers::MakeToolError(TEXT("No active editor world is available."));
	}

	FString ClassFilter;
	Args->TryGetStringField(TEXT("class_filter"), ClassFilter);

	FString FolderFilter;
	Args->TryGetStringField(TEXT("folder_filter"), FolderFilter);

	bool bIncludeComponents = true;
	Args->TryGetBoolField(TEXT("include_components"), bIncludeComponents);

	TSharedPtr<FJsonObject> Hierarchy = FUnrealMCPIndexer::BuildSceneHierarchyJson(
		World, ClassFilter, FolderFilter, bIncludeComponents);
	return UnrealMCPToolHelpers::MakeToolSuccess(Hierarchy);
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteInspectAsset(const TSharedPtr<FJsonObject>& Args)
{
	FString AssetPath;
	if (!Args->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		return UnrealMCPToolHelpers::MakeToolError(TEXT("Missing required parameter 'asset_path'."));
	}

	FString Error;
	TSharedPtr<FJsonObject> AssetJson = FUnrealMCPIndexer::InspectAssetJson(AssetPath, Error);
	if (!AssetJson.IsValid())
	{
		return UnrealMCPToolHelpers::MakeToolError(Error);
	}
	return UnrealMCPToolHelpers::MakeToolSuccess(AssetJson);
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteSpawnOrModifyActor(const TSharedPtr<FJsonObject>& Args)
{
	using namespace UnrealMCPToolHelpers;

	UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (!World)
	{
		return MakeToolError(TEXT("No active editor world is available."));
	}

	FString Mode = TEXT("auto");
	Args->TryGetStringField(TEXT("mode"), Mode);

	FString ActorName;
	Args->TryGetStringField(TEXT("actor_name"), ActorName);

	FString ActorClassStr;
	Args->TryGetStringField(TEXT("actor_class"), ActorClassStr);

	AActor* TargetActor = !ActorName.IsEmpty() ? FindActorByNameOrLabel(World, ActorName) : nullptr;

	if (Mode.Equals(TEXT("modify"), ESearchCase::IgnoreCase) && !TargetActor)
	{
		return MakeToolError(FString::Printf(TEXT("Actor '%s' was not found in the current level."), *ActorName));
	}

	FScopedTransaction Transaction(FText::FromString(TEXT("UnrealMCP: Spawn or Modify Actor")));
	bool bSpawned = false;

	if (!TargetActor || Mode.Equals(TEXT("spawn"), ESearchCase::IgnoreCase))
	{
		if (ActorClassStr.IsEmpty())
		{
			return MakeToolError(TEXT("Spawning an actor requires 'actor_class'."));
		}

		UClass* ActorClass = ResolveActorClass(ActorClassStr);
		if (!ActorClass || ActorClass->HasAnyClassFlags(CLASS_Abstract))
		{
			return MakeToolError(FString::Printf(TEXT("Invalid or abstract actor class '%s'."), *ActorClassStr));
		}

		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
		TryGetVectorField(Args, TEXT("location"), Location);
		TryGetRotatorField(Args, TEXT("rotation"), Rotation);

		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (!ActorName.IsEmpty() && Mode.Equals(TEXT("spawn"), ESearchCase::IgnoreCase))
		{
			SpawnParams.Name = FName(*ActorName);
			SpawnParams.NameMode = FActorSpawnParameters::ESpawnActorNameMode::Requested;
		}

		TargetActor = World->SpawnActor<AActor>(ActorClass, Location, Rotation, SpawnParams);
		if (!TargetActor)
		{
			return MakeToolError(FString::Printf(TEXT("Failed to spawn actor of class '%s'."), *ActorClassStr));
		}
		bSpawned = true;
	}

	TargetActor->Modify();

	// Transform updates
	FVector Location = TargetActor->GetActorLocation();
	FRotator Rotation = TargetActor->GetActorRotation();
	FVector Scale = TargetActor->GetActorScale3D();
	bool bTransformChanged = false;

	if (!bSpawned && TryGetVectorField(Args, TEXT("location"), Location))
	{
		bTransformChanged = true;
	}
	if (!bSpawned && TryGetRotatorField(Args, TEXT("rotation"), Rotation))
	{
		bTransformChanged = true;
	}
	if (TryGetVectorField(Args, TEXT("scale"), Scale))
	{
		bTransformChanged = true;
	}

	if (bTransformChanged)
	{
		TargetActor->SetActorLocationAndRotation(Location, Rotation);
		TargetActor->SetActorScale3D(Scale);
	}

	FString Label;
	if (Args->TryGetStringField(TEXT("label"), Label) && !Label.IsEmpty())
	{
		TargetActor->SetActorLabel(Label);
	}

	FString FolderPath;
	if (Args->TryGetStringField(TEXT("folder_path"), FolderPath))
	{
		TargetActor->SetFolderPath(FName(*FolderPath));
	}

	FString ParentActorName;
	if (Args->TryGetStringField(TEXT("parent_actor"), ParentActorName) && !ParentActorName.IsEmpty())
	{
		if (AActor* ParentActor = FindActorByNameOrLabel(World, ParentActorName))
		{
			TargetActor->AttachToActor(ParentActor, FAttachmentTransformRules::KeepWorldTransform);
		}
		else
		{
			return MakeToolError(FString::Printf(TEXT("Parent actor '%s' not found."), *ParentActorName));
		}
	}

	if (Args->HasTypedField<EJson::Array>(TEXT("tags")))
	{
		TargetActor->Tags.Reset();
		for (const TSharedPtr<FJsonValue>& Val : Args->GetArrayField(TEXT("tags")))
		{
			FString TagStr;
			if (Val->TryGetString(TagStr))
			{
				TargetActor->Tags.Add(FName(*TagStr));
			}
		}
	}

	TArray<FString> AppliedProperties;
	TArray<FString> PropertyErrors;
	if (Args->HasTypedField<EJson::Object>(TEXT("properties")))
	{
		const TSharedPtr<FJsonObject> PropsObj = Args->GetObjectField(TEXT("properties"));
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : PropsObj->Values)
		{
			FProperty* Prop = TargetActor->GetClass()->FindPropertyByName(FName(*Pair.Key));
			if (!Prop)
			{
				PropertyErrors.Add(FString::Printf(TEXT("Property '%s' not found on %s."), *Pair.Key, *TargetActor->GetClass()->GetName()));
				continue;
			}

			FString TextValue;
			if (!Pair.Value->TryGetString(TextValue))
			{
				double NumVal = 0.0;
				bool BoolVal = false;
				if (Pair.Value->TryGetNumber(NumVal))
				{
					TextValue = FString::SanitizeFloat(NumVal);
				}
				else if (Pair.Value->TryGetBool(BoolVal))
				{
					TextValue = BoolVal ? TEXT("True") : TEXT("False");
				}
			}

			TargetActor->PreEditChange(Prop);
			void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(TargetActor);
			if (Prop->ImportText_Direct(*TextValue, ValuePtr, TargetActor, PPF_None))
			{
				FPropertyChangedEvent ChangedEvent(Prop);
				TargetActor->PostEditChangeProperty(ChangedEvent);
				AppliedProperties.Add(Pair.Key);
			}
			else
			{
				PropertyErrors.Add(FString::Printf(TEXT("Failed to import value '%s' into property '%s'."), *TextValue, *Pair.Key));
			}
		}
	}

	TargetActor->MarkPackageDirty();

	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetBoolField(TEXT("spawned"), bSpawned);
	Payload->SetStringField(TEXT("name"), TargetActor->GetName());
	Payload->SetStringField(TEXT("label"), TargetActor->GetActorLabel());
	Payload->SetStringField(TEXT("class"), TargetActor->GetClass()->GetPathName());

	TArray<TSharedPtr<FJsonValue>> AppliedArr;
	for (const FString& P : AppliedProperties) AppliedArr.Add(MakeShared<FJsonValueString>(P));
	Payload->SetArrayField(TEXT("appliedProperties"), AppliedArr);

	if (PropertyErrors.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> ErrArr;
		for (const FString& E : PropertyErrors) ErrArr.Add(MakeShared<FJsonValueString>(E));
		Payload->SetArrayField(TEXT("propertyWarnings"), ErrArr);
	}

	return MakeToolSuccess(Payload);
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteEditGraphNodes(const TSharedPtr<FJsonObject>& Args)
{
	using namespace UnrealMCPToolHelpers;

	FString AssetPath;
	FString Action;
	if (!Args->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		return MakeToolError(TEXT("Missing required parameter 'asset_path'."));
	}
	if (!Args->TryGetStringField(TEXT("action"), Action) || Action.IsEmpty())
	{
		return MakeToolError(TEXT("Missing required parameter 'action'."));
	}

	UObject* AssetObject = StaticLoadObject(UObject::StaticClass(), nullptr, *AssetPath);
	if (!AssetObject)
	{
		return MakeToolError(FString::Printf(TEXT("Unable to load asset '%s'."), *AssetPath));
	}

	bool bCompile = true;
	Args->TryGetBoolField(TEXT("compile"), bCompile);

	double PosX = 0.0;
	double PosY = 0.0;
	Args->TryGetNumberField(TEXT("pos_x"), PosX);
	Args->TryGetNumberField(TEXT("pos_y"), PosY);

	FScopedTransaction Transaction(FText::FromString(TEXT("UnrealMCP: Edit Graph Nodes")));

	// --- Blueprint Graph Editing ---
	if (UBlueprint* Blueprint = Cast<UBlueprint>(AssetObject))
	{
		FString GraphName;
		Args->TryGetStringField(TEXT("graph_name"), GraphName);
		UEdGraph* Graph = FindBlueprintGraph(Blueprint, GraphName);
		if (!Graph)
		{
			return MakeToolError(FString::Printf(TEXT("Could not find Blueprint graph '%s'."), *GraphName));
		}

		Blueprint->Modify();
		Graph->Modify();

		TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
		Payload->SetStringField(TEXT("assetPath"), Blueprint->GetPathName());
		Payload->SetStringField(TEXT("graphName"), Graph->GetName());
		Payload->SetStringField(TEXT("action"), Action);

		if (Action.Equals(TEXT("add_node"), ESearchCase::IgnoreCase))
		{
			FString NodeType;
			if (!Args->TryGetStringField(TEXT("node_type"), NodeType) || NodeType.IsEmpty())
			{
				return MakeToolError(TEXT("Missing 'node_type' for add_node."));
			}

			UEdGraphNode* CreatedNode = nullptr;

			if (NodeType.Equals(TEXT("CallFunction"), ESearchCase::IgnoreCase))
			{
				FString FuncName;
				if (!Args->TryGetStringField(TEXT("function_name"), FuncName) || FuncName.IsEmpty())
				{
					return MakeToolError(TEXT("CallFunction node requires 'function_name'."));
				}

				UClass* OwnerClass = UKismetSystemLibrary::StaticClass();
				FString OwnerStr;
				if (Args->TryGetStringField(TEXT("function_owner"), OwnerStr) && !OwnerStr.IsEmpty())
				{
					if (UClass* CustomOwner = ResolveAnyClass(OwnerStr))
					{
						OwnerClass = CustomOwner;
					}
				}
				else if (Blueprint->GeneratedClass && Blueprint->GeneratedClass->FindFunctionByName(FName(*FuncName)))
				{
					OwnerClass = Blueprint->GeneratedClass;
				}

				UFunction* TargetFunc = OwnerClass ? OwnerClass->FindFunctionByName(FName(*FuncName)) : nullptr;
				if (!TargetFunc)
				{
					return MakeToolError(FString::Printf(TEXT("Function '%s' not found on class '%s'."),
						*FuncName, OwnerClass ? *OwnerClass->GetName() : TEXT("None")));
				}

				UK2Node_CallFunction* FuncNode = NewObject<UK2Node_CallFunction>(Graph);
				FuncNode->SetFromFunction(TargetFunc);
				FuncNode->NodePosX = static_cast<int32>(PosX);
				FuncNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(FuncNode, true, false);
				FuncNode->AllocateDefaultPins();
				CreatedNode = FuncNode;
			}
			else if (NodeType.Equals(TEXT("CustomEvent"), ESearchCase::IgnoreCase))
			{
				FString EventName = TEXT("CustomEvent");
				Args->TryGetStringField(TEXT("variable_name"), EventName);
				UK2Node_CustomEvent* EventNode = NewObject<UK2Node_CustomEvent>(Graph);
				EventNode->CustomFunctionName = FName(*EventName);
				EventNode->NodePosX = static_cast<int32>(PosX);
				EventNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(EventNode, true, false);
				EventNode->AllocateDefaultPins();

				if (Args->HasTypedField<EJson::Array>(TEXT("params")))
				{
					for (const TSharedPtr<FJsonValue>& ParamVal : Args->GetArrayField(TEXT("params")))
					{
						const TSharedPtr<FJsonObject> ParamObj = ParamVal->AsObject();
						if (!ParamObj.IsValid()) continue;
						FString PName, PCat, PSub;
						bool bIsArr = false;
						ParamObj->TryGetStringField(TEXT("name"), PName);
						ParamObj->TryGetStringField(TEXT("category"), PCat);
						ParamObj->TryGetStringField(TEXT("sub_category_object"), PSub);
						ParamObj->TryGetBoolField(TEXT("is_array"), bIsArr);
						FEdGraphPinType PType;
						FString PinErr;
						if (!PName.IsEmpty() && BuildPinTypeFromJson(PCat, PSub, bIsArr, PType, PinErr))
						{
							EventNode->CreateUserDefinedPin(FName(*PName), PType, EGPD_Output);
						}
					}
				}
				CreatedNode = EventNode;
			}
			else if (NodeType.Equals(TEXT("CallArrayFunction"), ESearchCase::IgnoreCase))
			{
				FString FuncName;
				if (!Args->TryGetStringField(TEXT("function_name"), FuncName) || FuncName.IsEmpty())
				{
					return MakeToolError(TEXT("CallArrayFunction requires 'function_name' (e.g. 'Array_Length', 'Array_Get', 'Array_Add', 'Array_Clear')."));
				}
				UFunction* ArrayFunc = UKismetArrayLibrary::StaticClass()->FindFunctionByName(FName(*FuncName));
				if (!ArrayFunc)
				{
					return MakeToolError(FString::Printf(TEXT("Function '%s' not found on UKismetArrayLibrary."), *FuncName));
				}
				UK2Node_CallArrayFunction* ArrayNode = NewObject<UK2Node_CallArrayFunction>(Graph);
				ArrayNode->SetFromFunction(ArrayFunc);
				ArrayNode->NodePosX = static_cast<int32>(PosX);
				ArrayNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(ArrayNode, true, false);
				ArrayNode->AllocateDefaultPins();
				CreatedNode = ArrayNode;
			}
			else if (NodeType.Equals(TEXT("DynamicCast"), ESearchCase::IgnoreCase))
			{
				FString TargetClassStr;
				if (!Args->TryGetStringField(TEXT("target_class"), TargetClassStr) || TargetClassStr.IsEmpty())
				{
					return MakeToolError(TEXT("DynamicCast requires 'target_class'."));
				}
				UClass* TargetClass = ResolveAnyClass(TargetClassStr);
				if (!TargetClass)
				{
					return MakeToolError(FString::Printf(TEXT("Target class '%s' not found."), *TargetClassStr));
				}
				UK2Node_DynamicCast* CastNode = NewObject<UK2Node_DynamicCast>(Graph);
				CastNode->TargetType = TargetClass;
				CastNode->NodePosX = static_cast<int32>(PosX);
				CastNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(CastNode, true, false);
				CastNode->AllocateDefaultPins();
				CreatedNode = CastNode;
			}
			else if (NodeType.Equals(TEXT("Self"), ESearchCase::IgnoreCase))
			{
				UK2Node_Self* SelfNode = NewObject<UK2Node_Self>(Graph);
				SelfNode->NodePosX = static_cast<int32>(PosX);
				SelfNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(SelfNode, true, false);
				SelfNode->AllocateDefaultPins();
				CreatedNode = SelfNode;
			}
			else if (NodeType.Equals(TEXT("Knot"), ESearchCase::IgnoreCase))
			{
				UK2Node_Knot* KnotNode = NewObject<UK2Node_Knot>(Graph);
				KnotNode->NodePosX = static_cast<int32>(PosX);
				KnotNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(KnotNode, true, false);
				KnotNode->AllocateDefaultPins();
				CreatedNode = KnotNode;
			}
			else if (NodeType.Equals(TEXT("Select"), ESearchCase::IgnoreCase))
			{
				UK2Node_Select* SelectNode = NewObject<UK2Node_Select>(Graph);
				SelectNode->NodePosX = static_cast<int32>(PosX);
				SelectNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(SelectNode, true, false);
				SelectNode->AllocateDefaultPins();
				CreatedNode = SelectNode;
			}
			else if (NodeType.Equals(TEXT("SpawnActorFromClass"), ESearchCase::IgnoreCase))
			{
				UK2Node_SpawnActorFromClass* SpawnNode = NewObject<UK2Node_SpawnActorFromClass>(Graph);
				SpawnNode->NodePosX = static_cast<int32>(PosX);
				SpawnNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(SpawnNode, true, false);
				SpawnNode->AllocateDefaultPins();

				FString ActorClassStr;
				if (Args->TryGetStringField(TEXT("actor_class"), ActorClassStr) && !ActorClassStr.IsEmpty())
				{
					UClass* ActorClass = ResolveActorClass(ActorClassStr);
					if (!ActorClass)
					{
						return MakeToolError(FString::Printf(TEXT("Failed to resolve actor_class '%s'."), *ActorClassStr));
					}
					if (UEdGraphPin* ClassPin = SpawnNode->GetClassPin())
					{
						if (const UEdGraphSchema* Schema = Graph->GetSchema())
						{
							Schema->TrySetDefaultObject(*ClassPin, ActorClass);
						}
					}
				}
				CreatedNode = SpawnNode;
			}
			else if (NodeType.Equals(TEXT("Branch"), ESearchCase::IgnoreCase))
			{
				UK2Node_IfThenElse* BranchNode = NewObject<UK2Node_IfThenElse>(Graph);
				BranchNode->NodePosX = static_cast<int32>(PosX);
				BranchNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(BranchNode, true, false);
				BranchNode->AllocateDefaultPins();
				CreatedNode = BranchNode;
			}
			else if (NodeType.Equals(TEXT("VariableGet"), ESearchCase::IgnoreCase) ||
				NodeType.Equals(TEXT("VariableSet"), ESearchCase::IgnoreCase))
			{
				FString VarName;
				if (!Args->TryGetStringField(TEXT("variable_name"), VarName) || VarName.IsEmpty())
				{
					return MakeToolError(TEXT("VariableGet/VariableSet requires 'variable_name'."));
				}
				UK2Node_Variable* VarNode = NodeType.Equals(TEXT("VariableGet"), ESearchCase::IgnoreCase)
					? static_cast<UK2Node_Variable*>(NewObject<UK2Node_VariableGet>(Graph))
					: static_cast<UK2Node_Variable*>(NewObject<UK2Node_VariableSet>(Graph));

				FString TargetClassStr;
				if (Args->TryGetStringField(TEXT("target_class"), TargetClassStr) && !TargetClassStr.IsEmpty())
				{
					UClass* TargetClass = ResolveAnyClass(TargetClassStr);
					if (!TargetClass)
					{
						return MakeToolError(FString::Printf(TEXT("Target class '%s' not found."), *TargetClassStr));
					}
					VarNode->VariableReference.SetExternalMember(FName(*VarName), TargetClass);
				}
				else
				{
					VarNode->VariableReference.SetSelfMember(FName(*VarName));
				}
				VarNode->NodePosX = static_cast<int32>(PosX);
				VarNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(VarNode, true, false);
				VarNode->AllocateDefaultPins();
				CreatedNode = VarNode;
			}
			else if (NodeType.Equals(TEXT("GetDataTableRow"), ESearchCase::IgnoreCase))
			{
				UK2Node_GetDataTableRow* DtNode = NewObject<UK2Node_GetDataTableRow>(Graph);
				DtNode->NodePosX = static_cast<int32>(PosX);
				DtNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(DtNode, true, false);
				DtNode->AllocateDefaultPins();

				FString DataTablePath;
				if (Args->TryGetStringField(TEXT("data_table"), DataTablePath) && !DataTablePath.IsEmpty())
				{
					if (UDataTable* DataTableObj = Cast<UDataTable>(StaticLoadObject(UDataTable::StaticClass(), nullptr, *DataTablePath)))
					{
						if (UEdGraphPin* DtPin = DtNode->GetDataTablePin())
						{
							if (const UEdGraphSchema* Schema = Graph->GetSchema())
							{
								Schema->TrySetDefaultObject(*DtPin, DataTableObj);
							}
						}
					}
					else
					{
						return MakeToolError(FString::Printf(TEXT("Failed to load DataTable '%s'."), *DataTablePath));
					}
				}
				CreatedNode = DtNode;
			}
			else if (NodeType.Equals(TEXT("BreakStruct"), ESearchCase::IgnoreCase) ||
				NodeType.Equals(TEXT("MakeStruct"), ESearchCase::IgnoreCase))
			{
				FString StructPath;
				if (!Args->TryGetStringField(TEXT("struct_path"), StructPath) || StructPath.IsEmpty())
				{
					return MakeToolError(TEXT("BreakStruct/MakeStruct requires 'struct_path'."));
				}
				UScriptStruct* ScriptStruct = Cast<UScriptStruct>(StaticLoadObject(UScriptStruct::StaticClass(), nullptr, *StructPath));
				if (!ScriptStruct)
				{
					return MakeToolError(FString::Printf(TEXT("Failed to load UScriptStruct '%s'."), *StructPath));
				}
				if (NodeType.Equals(TEXT("BreakStruct"), ESearchCase::IgnoreCase))
				{
					UK2Node_BreakStruct* BreakNode = NewObject<UK2Node_BreakStruct>(Graph);
					BreakNode->StructType = ScriptStruct;
					BreakNode->NodePosX = static_cast<int32>(PosX);
					BreakNode->NodePosY = static_cast<int32>(PosY);
					Graph->AddNode(BreakNode, true, false);
					BreakNode->AllocateDefaultPins();
					CreatedNode = BreakNode;
				}
				else
				{
					UK2Node_MakeStruct* MakeNode = NewObject<UK2Node_MakeStruct>(Graph);
					MakeNode->StructType = ScriptStruct;
					MakeNode->NodePosX = static_cast<int32>(PosX);
					MakeNode->NodePosY = static_cast<int32>(PosY);
					Graph->AddNode(MakeNode, true, false);
					MakeNode->AllocateDefaultPins();
					CreatedNode = MakeNode;
				}
			}
			else if (NodeType.Equals(TEXT("AddDelegate"), ESearchCase::IgnoreCase) ||
				NodeType.Equals(TEXT("RemoveDelegate"), ESearchCase::IgnoreCase) ||
				NodeType.Equals(TEXT("ClearDelegate"), ESearchCase::IgnoreCase) ||
				NodeType.Equals(TEXT("CallDelegate"), ESearchCase::IgnoreCase))
			{
				FString DelegateName;
				if (!Args->TryGetStringField(TEXT("variable_name"), DelegateName) || DelegateName.IsEmpty())
				{
					return MakeToolError(TEXT("Delegate node requires 'variable_name' (delegate property name)."));
				}
				UClass* OwnerClass = Blueprint->GeneratedClass;
				FString TargetClassStr;
				if (Args->TryGetStringField(TEXT("target_class"), TargetClassStr) && !TargetClassStr.IsEmpty())
				{
					OwnerClass = ResolveAnyClass(TargetClassStr);
				}
				if (!OwnerClass)
				{
					return MakeToolError(TEXT("Could not resolve owner class for delegate."));
				}
				FMulticastDelegateProperty* DelegateProp = FindFProperty<FMulticastDelegateProperty>(OwnerClass, FName(*DelegateName));
				if (!DelegateProp)
				{
					return MakeToolError(FString::Printf(TEXT("Delegate property '%s' not found on '%s'."), *DelegateName, *OwnerClass->GetName()));
				}
				UK2Node_BaseMCDelegate* DelegateNode = nullptr;
				if (NodeType.Equals(TEXT("AddDelegate"), ESearchCase::IgnoreCase))
				{
					DelegateNode = NewObject<UK2Node_AddDelegate>(Graph);
				}
				else if (NodeType.Equals(TEXT("RemoveDelegate"), ESearchCase::IgnoreCase))
				{
					DelegateNode = NewObject<UK2Node_RemoveDelegate>(Graph);
				}
				else if (NodeType.Equals(TEXT("ClearDelegate"), ESearchCase::IgnoreCase))
				{
					DelegateNode = NewObject<UK2Node_ClearDelegate>(Graph);
				}
				else
				{
					DelegateNode = NewObject<UK2Node_CallDelegate>(Graph);
				}
				const bool bSelf = (OwnerClass == Blueprint->GeneratedClass || OwnerClass == Blueprint->SkeletonGeneratedClass);
				DelegateNode->SetFromProperty(DelegateProp, bSelf, OwnerClass);
				DelegateNode->NodePosX = static_cast<int32>(PosX);
				DelegateNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(DelegateNode, true, false);
				DelegateNode->AllocateDefaultPins();
				CreatedNode = DelegateNode;
			}
			else if (NodeType.Equals(TEXT("CreateDelegate"), ESearchCase::IgnoreCase))
			{
				UK2Node_CreateDelegate* CreateDelNode = NewObject<UK2Node_CreateDelegate>(Graph);
				FString FuncName;
				if (Args->TryGetStringField(TEXT("function_name"), FuncName) && !FuncName.IsEmpty())
				{
					CreateDelNode->SetFunction(FName(*FuncName));
				}
				CreateDelNode->NodePosX = static_cast<int32>(PosX);
				CreateDelNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(CreateDelNode, true, false);
				CreateDelNode->AllocateDefaultPins();
				if (!FuncName.IsEmpty())
				{
					CreateDelNode->HandleAnyChange();
				}
				CreatedNode = CreateDelNode;
			}
			else if (NodeType.Equals(TEXT("MacroInstance"), ESearchCase::IgnoreCase))
			{
				FString MacroName = TEXT("ForEachLoop");
				Args->TryGetStringField(TEXT("macro_name"), MacroName);
				FString MacroBpPath = TEXT("/Engine/EditorBlueprintResources/StandardMacros.StandardMacros");
				Args->TryGetStringField(TEXT("macro_blueprint"), MacroBpPath);
				UBlueprint* MacroLibrary = Cast<UBlueprint>(StaticLoadObject(UBlueprint::StaticClass(), nullptr, *MacroBpPath));
				if (!MacroLibrary)
				{
					return MakeToolError(FString::Printf(TEXT("Failed to load macro library '%s'."), *MacroBpPath));
				}
				UEdGraph* TargetMacro = nullptr;
				for (UEdGraph* MacroGraph : MacroLibrary->MacroGraphs)
				{
					if (MacroGraph && MacroGraph->GetName().Equals(MacroName, ESearchCase::IgnoreCase))
					{
						TargetMacro = MacroGraph;
						break;
					}
				}
				if (!TargetMacro)
				{
					return MakeToolError(FString::Printf(TEXT("Macro '%s' not found in '%s'."), *MacroName, *MacroBpPath));
				}
				UK2Node_MacroInstance* MacroNode = NewObject<UK2Node_MacroInstance>(Graph);
				MacroNode->SetMacroGraph(TargetMacro);
				MacroNode->NodePosX = static_cast<int32>(PosX);
				MacroNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(MacroNode, true, false);
				MacroNode->AllocateDefaultPins();
				CreatedNode = MacroNode;
			}
			else if (NodeType.Equals(TEXT("CreateWidget"), ESearchCase::IgnoreCase))
			{
				UClass* CreateWidgetNodeClass = LoadClass<UK2Node_ConstructObjectFromClass>(
					nullptr, TEXT("/Script/UMGEditor.K2Node_CreateWidget"));
				if (!CreateWidgetNodeClass)
				{
					return MakeToolError(TEXT("Failed to load UK2Node_CreateWidget class."));
				}
				UK2Node_ConstructObjectFromClass* CreateNode = NewObject<UK2Node_ConstructObjectFromClass>(Graph, CreateWidgetNodeClass);
				CreateNode->NodePosX = static_cast<int32>(PosX);
				CreateNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(CreateNode, true, false);
				CreateNode->AllocateDefaultPins();

				FString WidgetClassStr;
				if (Args->TryGetStringField(TEXT("widget_class"), WidgetClassStr) && !WidgetClassStr.IsEmpty())
				{
					UClass* WidgetClass = ResolveWidgetClass(WidgetClassStr);
					if (!WidgetClass)
					{
						return MakeToolError(FString::Printf(TEXT("Failed to resolve widget_class '%s'."), *WidgetClassStr));
					}
					if (UEdGraphPin* ClassPin = CreateNode->GetClassPin())
					{
						if (const UEdGraphSchema* Schema = Graph->GetSchema())
						{
							Schema->TrySetDefaultObject(*ClassPin, WidgetClass);
						}
					}
				}
				CreatedNode = CreateNode;
			}
			else if (NodeType.Equals(TEXT("EnhancedInputAction"), ESearchCase::IgnoreCase))
			{
				FString InputActionPath;
				if (!Args->TryGetStringField(TEXT("input_action"), InputActionPath) || InputActionPath.IsEmpty())
				{
					return MakeToolError(TEXT("EnhancedInputAction requires 'input_action' (UInputAction asset path)."));
				}
				UObject* InputActionObj = StaticLoadObject(UObject::StaticClass(), nullptr, *InputActionPath);
				if (!InputActionObj)
				{
					return MakeToolError(FString::Printf(TEXT("Failed to load UInputAction '%s'."), *InputActionPath));
				}
				UClass* EiaNodeClass = LoadClass<UK2Node>(nullptr, TEXT("/Script/InputBlueprintNodes.K2Node_EnhancedInputAction"));
				if (!EiaNodeClass)
				{
					return MakeToolError(TEXT("Failed to load UK2Node_EnhancedInputAction class (is EnhancedInput plugin enabled?)."));
				}
				UK2Node* EiaNode = NewObject<UK2Node>(Graph, EiaNodeClass);
				if (FObjectProperty* ActionProp = FindFProperty<FObjectProperty>(EiaNodeClass, TEXT("InputAction")))
				{
					ActionProp->SetObjectPropertyValue_InContainer(EiaNode, InputActionObj);
				}
				else
				{
					return MakeToolError(TEXT("Could not find 'InputAction' property on UK2Node_EnhancedInputAction."));
				}
				EiaNode->NodePosX = static_cast<int32>(PosX);
				EiaNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(EiaNode, true, false);
				EiaNode->AllocateDefaultPins();
				CreatedNode = EiaNode;
			}
			else if (NodeType.Equals(TEXT("Comment"), ESearchCase::IgnoreCase))
			{
				FString CommentText = TEXT("Comment");
				Args->TryGetStringField(TEXT("comment"), CommentText);
				UEdGraphNode_Comment* CommentNode = NewObject<UEdGraphNode_Comment>(Graph);
				CommentNode->NodeComment = CommentText;
				CommentNode->NodePosX = static_cast<int32>(PosX);
				CommentNode->NodePosY = static_cast<int32>(PosY);
				Graph->AddNode(CommentNode, true, false);
				CreatedNode = CommentNode;
			}
			else
			{
				return MakeToolError(FString::Printf(TEXT("Unsupported Blueprint node_type '%s'."), *NodeType));
			}

			if (!CreatedNode->NodeGuid.IsValid())
			{
				CreatedNode->CreateNewGuid();
			}

			Payload->SetStringField(TEXT("nodeGuid"), CreatedNode->NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
			Payload->SetStringField(TEXT("nodeTitle"), CreatedNode->GetNodeTitle(ENodeTitleType::FullTitle).ToString());

			TArray<TSharedPtr<FJsonValue>> PinsArr;
			for (const UEdGraphPin* Pin : CreatedNode->Pins)
			{
				if (!Pin) continue;
				TSharedPtr<FJsonObject> PinObj = MakeShared<FJsonObject>();
				PinObj->SetStringField(TEXT("name"), Pin->PinName.ToString());
				PinObj->SetStringField(TEXT("direction"), Pin->Direction == EGPD_Input ? TEXT("Input") : TEXT("Output"));
				PinObj->SetStringField(TEXT("category"), Pin->PinType.PinCategory.ToString());
				PinsArr.Add(MakeShared<FJsonValueObject>(PinObj));
			}
			Payload->SetArrayField(TEXT("pins"), PinsArr);
		}
		else if (Action.Equals(TEXT("set_pin_default"), ESearchCase::IgnoreCase))
		{
			FString NodeGuidStr, PinName;
			if (!Args->TryGetStringField(TEXT("node_guid"), NodeGuidStr) ||
				!Args->TryGetStringField(TEXT("pin_name"), PinName))
			{
				return MakeToolError(TEXT("set_pin_default requires 'node_guid' and 'pin_name'."));
			}
			UEdGraphNode* Node = FindGraphNodeByGuid(Graph, NodeGuidStr);
			if (!Node)
			{
				return MakeToolError(FString::Printf(TEXT("Node '%s' not found in graph."), *NodeGuidStr));
			}
			UEdGraphPin* Pin = FindPinByName(Node, PinName);
			if (!Pin)
			{
				return MakeToolError(FString::Printf(TEXT("Pin '%s' not found on node."), *PinName));
			}
			const UEdGraphSchema* Schema = Graph->GetSchema();
			if (!Schema)
			{
				return MakeToolError(TEXT("Graph has no schema."));
			}

			FString DefaultObjPath;
			if (Args->TryGetStringField(TEXT("default_object_path"), DefaultObjPath) && !DefaultObjPath.IsEmpty())
			{
				UObject* Obj = StaticLoadObject(UObject::StaticClass(), nullptr, *DefaultObjPath);
				if (!Obj)
				{
					return MakeToolError(FString::Printf(TEXT("Failed to load default_object_path '%s'."), *DefaultObjPath));
				}
				Schema->TrySetDefaultObject(*Pin, Obj);
			}
			else
			{
				FString DefaultVal;
				Args->TryGetStringField(TEXT("default_value"), DefaultVal);
				Schema->TrySetDefaultValue(*Pin, DefaultVal);
			}
			Payload->SetStringField(TEXT("nodeGuid"), NodeGuidStr);
			Payload->SetStringField(TEXT("pinName"), PinName);
		}
		else if (Action.Equals(TEXT("add_dispatcher"), ESearchCase::IgnoreCase))
		{
			FString DispatcherName;
			if (!Args->TryGetStringField(TEXT("dispatcher_name"), DispatcherName) || DispatcherName.IsEmpty())
			{
				return MakeToolError(TEXT("add_dispatcher requires 'dispatcher_name'."));
			}
			const FName DispatcherFName(*DispatcherName);

			FEdGraphPinType DelegateType;
			DelegateType.PinCategory = UEdGraphSchema_K2::PC_MCDelegate;
			if (!FBlueprintEditorUtils::AddMemberVariable(Blueprint, DispatcherFName, DelegateType))
			{
				return MakeToolError(FString::Printf(TEXT("Failed to add multicast delegate member '%s' (it may already exist)."), *DispatcherName));
			}

			UEdGraph* DelegateGraph = FBlueprintEditorUtils::CreateNewGraph(
				Blueprint, DispatcherFName, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			if (!DelegateGraph)
			{
				return MakeToolError(TEXT("Failed to create delegate signature graph."));
			}
			DelegateGraph->bEditable = false;
			const UEdGraphSchema_K2* K2Schema = Cast<const UEdGraphSchema_K2>(DelegateGraph->GetSchema());
			if (K2Schema)
			{
				K2Schema->CreateDefaultNodesForGraph(*DelegateGraph);
				K2Schema->CreateFunctionGraphTerminators(*DelegateGraph, static_cast<UClass*>(nullptr));
				K2Schema->AddExtraFunctionFlags(DelegateGraph, FUNC_BlueprintCallable | FUNC_BlueprintEvent | FUNC_Public);
				K2Schema->MarkFunctionEntryAsEditable(DelegateGraph, true);
			}
			Blueprint->DelegateSignatureGraphs.Add(DelegateGraph);

			FString ParamName, ParamStructPath;
			if (Args->TryGetStringField(TEXT("param_name"), ParamName) && !ParamName.IsEmpty() &&
				Args->TryGetStringField(TEXT("param_struct_path"), ParamStructPath) && !ParamStructPath.IsEmpty())
			{
				UScriptStruct* ParamStruct = Cast<UScriptStruct>(StaticLoadObject(UScriptStruct::StaticClass(), nullptr, *ParamStructPath));
				if (!ParamStruct)
				{
					return MakeToolError(FString::Printf(TEXT("Failed to load param_struct_path '%s'."), *ParamStructPath));
				}
				if (UK2Node_EditablePinBase* EntryNode = FBlueprintEditorUtils::GetEntryNode(DelegateGraph))
				{
					FEdGraphPinType ParamType;
					ParamType.PinCategory = UEdGraphSchema_K2::PC_Struct;
					ParamType.PinSubCategoryObject = ParamStruct;
					EntryNode->CreateUserDefinedPin(FName(*ParamName), ParamType, EGPD_Output);
				}
			}

			Payload->SetStringField(TEXT("dispatcherName"), DispatcherName);
		}
		else if (Action.Equals(TEXT("remove_node"), ESearchCase::IgnoreCase))
		{
			FString NodeGuidStr;
			if (!Args->TryGetStringField(TEXT("node_guid"), NodeGuidStr))
			{
				return MakeToolError(TEXT("Missing 'node_guid' for remove_node."));
			}
			UEdGraphNode* Node = FindGraphNodeByGuid(Graph, NodeGuidStr);
			if (!Node)
			{
				return MakeToolError(FString::Printf(TEXT("Node '%s' not found in graph."), *NodeGuidStr));
			}
			Node->BreakAllNodeLinks();
			Graph->RemoveNode(Node);
			Payload->SetStringField(TEXT("removedNodeGuid"), NodeGuidStr);
		}
		else if (Action.Equals(TEXT("connect_pins"), ESearchCase::IgnoreCase) ||
			Action.Equals(TEXT("disconnect_pins"), ESearchCase::IgnoreCase))
		{
			FString FromGuid, FromPinName, ToGuid, ToPinName;
			if (!Args->TryGetStringField(TEXT("from_node_guid"), FromGuid) ||
				!Args->TryGetStringField(TEXT("from_pin"), FromPinName) ||
				!Args->TryGetStringField(TEXT("to_node_guid"), ToGuid) ||
				!Args->TryGetStringField(TEXT("to_pin"), ToPinName))
			{
				return MakeToolError(TEXT("connect_pins/disconnect_pins require from_node_guid, from_pin, to_node_guid, to_pin."));
			}

			UEdGraphNode* FromNode = FindGraphNodeByGuid(Graph, FromGuid);
			UEdGraphNode* ToNode = FindGraphNodeByGuid(Graph, ToGuid);
			if (!FromNode || !ToNode)
			{
				return MakeToolError(TEXT("Source or destination node GUID not found."));
			}

			UEdGraphPin* FromPin = FindPinByName(FromNode, FromPinName);
			UEdGraphPin* ToPin = FindPinByName(ToNode, ToPinName);
			if (!FromPin || !ToPin)
			{
				return MakeToolError(TEXT("Source or destination pin name not found on node."));
			}

			if (Action.Equals(TEXT("connect_pins"), ESearchCase::IgnoreCase))
			{
				const UEdGraphSchema* Schema = Graph->GetSchema();
				if (!Schema || !Schema->TryCreateConnection(FromPin, ToPin))
				{
					return MakeToolError(TEXT("Blueprint schema rejected the pin connection (incompatible types or directions)."));
				}
			}
			else
			{
				FromPin->BreakLinkTo(ToPin);
			}
		}
		else if (Action.Equals(TEXT("move_node"), ESearchCase::IgnoreCase))
		{
			FString NodeGuidStr;
			if (!Args->TryGetStringField(TEXT("node_guid"), NodeGuidStr))
			{
				return MakeToolError(TEXT("move_node requires 'node_guid'."));
			}
			UEdGraphNode* Node = FindGraphNodeByGuid(Graph, NodeGuidStr);
			if (!Node)
			{
				return MakeToolError(FString::Printf(TEXT("Node '%s' not found in graph."), *NodeGuidStr));
			}
			Node->Modify();
			Node->NodePosX = static_cast<int32>(PosX);
			Node->NodePosY = static_cast<int32>(PosY);
			Payload->SetStringField(TEXT("nodeGuid"), NodeGuidStr);
		}
		else if (Action.Equals(TEXT("break_all_links"), ESearchCase::IgnoreCase))
		{
			FString NodeGuidStr;
			if (!Args->TryGetStringField(TEXT("node_guid"), NodeGuidStr))
			{
				return MakeToolError(TEXT("break_all_links requires 'node_guid'."));
			}
			UEdGraphNode* Node = FindGraphNodeByGuid(Graph, NodeGuidStr);
			if (!Node)
			{
				return MakeToolError(FString::Printf(TEXT("Node '%s' not found in graph."), *NodeGuidStr));
			}
			Node->Modify();
			FString PinName;
			if (Args->TryGetStringField(TEXT("pin_name"), PinName) && !PinName.IsEmpty())
			{
				UEdGraphPin* Pin = FindPinByName(Node, PinName);
				if (!Pin)
				{
					return MakeToolError(FString::Printf(TEXT("Pin '%s' not found on node."), *PinName));
				}
				Pin->BreakAllPinLinks(true);
			}
			else
			{
				Node->BreakAllNodeLinks();
			}
			Payload->SetStringField(TEXT("nodeGuid"), NodeGuidStr);
		}
		else if (Action.Equals(TEXT("add_variable"), ESearchCase::IgnoreCase))
		{
			FString VarName, PinCat;
			if (!Args->TryGetStringField(TEXT("variable_name"), VarName) || VarName.IsEmpty() ||
				!Args->TryGetStringField(TEXT("pin_category"), PinCat) || PinCat.IsEmpty())
			{
				return MakeToolError(TEXT("add_variable requires 'variable_name' and 'pin_category'."));
			}
			FString SubObjPath, DefaultVal;
			bool bIsArray = false, bExposeOnSpawn = false, bInstanceEditable = false;
			Args->TryGetStringField(TEXT("sub_category_object"), SubObjPath);
			Args->TryGetStringField(TEXT("default_value"), DefaultVal);
			Args->TryGetBoolField(TEXT("is_array"), bIsArray);
			Args->TryGetBoolField(TEXT("expose_on_spawn"), bExposeOnSpawn);
			Args->TryGetBoolField(TEXT("instance_editable"), bInstanceEditable);

			FEdGraphPinType VarType;
			FString PinErr;
			if (!BuildPinTypeFromJson(PinCat, SubObjPath, bIsArray, VarType, PinErr))
			{
				return MakeToolError(PinErr);
			}

			const FName VarFName(*VarName);
			if (!FBlueprintEditorUtils::AddMemberVariable(Blueprint, VarFName, VarType, DefaultVal))
			{
				return MakeToolError(FString::Printf(TEXT("Failed to add variable '%s' (it may already exist)."), *VarName));
			}
			for (FBPVariableDescription& Desc : Blueprint->NewVariables)
			{
				if (Desc.VarName == VarFName)
				{
					if (bInstanceEditable || bExposeOnSpawn)
					{
						Desc.PropertyFlags &= ~CPF_DisableEditOnInstance;
					}
					if (bExposeOnSpawn)
					{
						Desc.PropertyFlags |= CPF_ExposeOnSpawn;
						FBlueprintEditorUtils::SetBlueprintVariableMetaData(
							Blueprint, VarFName, nullptr, FBlueprintMetadata::MD_ExposeOnSpawn, TEXT("true"));
					}
					break;
				}
			}
			Payload->SetStringField(TEXT("variableName"), VarName);
		}
		else if (Action.Equals(TEXT("remove_variable"), ESearchCase::IgnoreCase))
		{
			FString VarName;
			if (!Args->TryGetStringField(TEXT("variable_name"), VarName) || VarName.IsEmpty())
			{
				return MakeToolError(TEXT("remove_variable requires 'variable_name'."));
			}
			FBlueprintEditorUtils::RemoveMemberVariable(Blueprint, FName(*VarName));
			Payload->SetStringField(TEXT("removedVariable"), VarName);
		}
		else if (Action.Equals(TEXT("add_function"), ESearchCase::IgnoreCase))
		{
			FString FuncName;
			if (!Args->TryGetStringField(TEXT("function_name"), FuncName) || FuncName.IsEmpty())
			{
				return MakeToolError(TEXT("add_function requires 'function_name'."));
			}
			UEdGraph* NewFuncGraph = FBlueprintEditorUtils::CreateNewGraph(
				Blueprint, FName(*FuncName), UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			if (!NewFuncGraph)
			{
				return MakeToolError(TEXT("Failed to create function graph."));
			}
			FBlueprintEditorUtils::AddFunctionGraph<UClass>(Blueprint, NewFuncGraph, true, nullptr);
			Payload->SetStringField(TEXT("functionName"), NewFuncGraph->GetName());
		}
		else if (Action.Equals(TEXT("compile"), ESearchCase::IgnoreCase))
		{
			bCompile = true;
		}
		else
		{
			return MakeToolError(FString::Printf(TEXT("Unsupported action '%s'."), *Action));
		}

		FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
		if (bCompile)
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
			AppendBlueprintCompileReport(Blueprint, Payload);
		}
		Blueprint->MarkPackageDirty();
		return MakeToolSuccess(Payload);
	}

	// --- Material Graph Editing ---
	if (UMaterial* Material = Cast<UMaterial>(AssetObject))
	{
		Material->Modify();
		TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
		Payload->SetStringField(TEXT("assetPath"), Material->GetPathName());
		Payload->SetStringField(TEXT("action"), Action);

		if (Action.Equals(TEXT("add_node"), ESearchCase::IgnoreCase))
		{
			FString NodeType;
			if (!Args->TryGetStringField(TEXT("node_type"), NodeType) || NodeType.IsEmpty())
			{
				return MakeToolError(TEXT("Missing 'node_type' for Material add_node."));
			}
			UClass* ExprClass = ResolveMaterialExpressionClass(NodeType);
			if (!ExprClass)
			{
				return MakeToolError(FString::Printf(TEXT("Material expression class '%s' not found."), *NodeType));
			}
			UMaterialExpression* NewExpr = UMaterialEditingLibrary::CreateMaterialExpression(
				Material, ExprClass, static_cast<int32>(PosX), static_cast<int32>(PosY));
			if (!NewExpr)
			{
				return MakeToolError(TEXT("Failed to create material expression."));
			}
			Payload->SetStringField(TEXT("nodeGuid"), NewExpr->MaterialExpressionGuid.ToString(EGuidFormats::DigitsWithHyphens));
			Payload->SetStringField(TEXT("class"), NewExpr->GetClass()->GetName());
		}
		else if (Action.Equals(TEXT("remove_node"), ESearchCase::IgnoreCase))
		{
			FString NodeGuidStr;
			if (!Args->TryGetStringField(TEXT("node_guid"), NodeGuidStr))
			{
				return MakeToolError(TEXT("Missing 'node_guid' for remove_node."));
			}
			UMaterialExpression* Expr = FindMaterialExpressionByGuid(Material, NodeGuidStr);
			if (!Expr)
			{
				return MakeToolError(FString::Printf(TEXT("Material expression '%s' not found."), *NodeGuidStr));
			}
			UMaterialEditingLibrary::DeleteMaterialExpression(Material, Expr);
			Payload->SetStringField(TEXT("removedNodeGuid"), NodeGuidStr);
		}
		else if (Action.Equals(TEXT("connect_pins"), ESearchCase::IgnoreCase))
		{
			FString FromGuid, FromPinName, ToGuid, ToPinName;
			Args->TryGetStringField(TEXT("from_node_guid"), FromGuid);
			Args->TryGetStringField(TEXT("from_pin"), FromPinName);
			Args->TryGetStringField(TEXT("to_node_guid"), ToGuid);
			Args->TryGetStringField(TEXT("to_pin"), ToPinName);

			UMaterialExpression* FromExpr = FindMaterialExpressionByGuid(Material, FromGuid);
			if (!FromExpr)
			{
				return MakeToolError(FString::Printf(TEXT("Source material expression '%s' not found."), *FromGuid));
			}

			if (ToGuid.Equals(TEXT("MaterialRoot"), ESearchCase::IgnoreCase) || ToGuid.IsEmpty())
			{
				EMaterialProperty MatProp = MP_BaseColor;
				if (!ParseMaterialProperty(ToPinName, MatProp))
				{
					return MakeToolError(FString::Printf(TEXT("Unknown MaterialRoot property '%s'."), *ToPinName));
				}
				if (!UMaterialEditingLibrary::ConnectMaterialProperty(FromExpr, FromPinName, MatProp))
				{
					return MakeToolError(TEXT("Failed to connect expression to Material root property."));
				}
			}
			else
			{
				UMaterialExpression* ToExpr = FindMaterialExpressionByGuid(Material, ToGuid);
				if (!ToExpr)
				{
					return MakeToolError(FString::Printf(TEXT("Destination material expression '%s' not found."), *ToGuid));
				}
				if (!UMaterialEditingLibrary::ConnectMaterialExpressions(FromExpr, FromPinName, ToExpr, ToPinName))
				{
					return MakeToolError(TEXT("Failed to connect Material expressions."));
				}
			}
		}
		else if (Action.Equals(TEXT("disconnect_pins"), ESearchCase::IgnoreCase))
		{
			FString ToGuid, ToPinName;
			Args->TryGetStringField(TEXT("to_node_guid"), ToGuid);
			Args->TryGetStringField(TEXT("to_pin"), ToPinName);
			UMaterialExpression* ToExpr = FindMaterialExpressionByGuid(Material, ToGuid);
			if (!ToExpr)
			{
				return MakeToolError(TEXT("Destination material expression not found."));
			}
			for (int32 Idx = 0; ; ++Idx)
			{
				FExpressionInput* Input = ToExpr->GetInput(Idx);
				if (!Input) break;
				if (ToExpr->GetInputName(Idx).ToString().Equals(ToPinName, ESearchCase::IgnoreCase))
				{
					Input->Expression = nullptr;
					break;
				}
			}
		}
		else
		{
			return MakeToolError(FString::Printf(TEXT("Unsupported action '%s'."), *Action));
		}

		if (bCompile)
		{
			UMaterialEditingLibrary::RecompileMaterial(Material);
		}
		Material->MarkPackageDirty();
		return MakeToolSuccess(Payload);
	}

	return MakeToolError(FString::Printf(TEXT("Asset '%s' is neither a UBlueprint nor a UMaterial."), *AssetPath));
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteEditWidgetTree(const TSharedPtr<FJsonObject>& Args)
{
	using namespace UnrealMCPToolHelpers;

	FString AssetPath, Action;
	if (!Args->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		return MakeToolError(TEXT("Missing required parameter 'asset_path'."));
	}
	if (!Args->TryGetStringField(TEXT("action"), Action) || Action.IsEmpty())
	{
		return MakeToolError(TEXT("Missing required parameter 'action'."));
	}

	UWidgetBlueprint* WidgetBP = Cast<UWidgetBlueprint>(StaticLoadObject(UWidgetBlueprint::StaticClass(), nullptr, *AssetPath));
	if (!WidgetBP || !WidgetBP->WidgetTree)
	{
		return MakeToolError(FString::Printf(TEXT("Failed to load WidgetBlueprint or WidgetTree at '%s'."), *AssetPath));
	}

	bool bCompile = true;
	Args->TryGetBoolField(TEXT("compile"), bCompile);

	FScopedTransaction Transaction(FText::FromString(TEXT("UnrealMCP: Edit Widget Tree")));
	WidgetBP->Modify();
	WidgetBP->WidgetTree->Modify();

	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetStringField(TEXT("assetPath"), WidgetBP->GetPathName());
	Payload->SetStringField(TEXT("action"), Action);

	TArray<FString> AppliedProps, PropErrors;

	if (Action.Equals(TEXT("add_widget"), ESearchCase::IgnoreCase))
	{
		FString WidgetClassStr, WidgetName;
		if (!Args->TryGetStringField(TEXT("widget_class"), WidgetClassStr) || WidgetClassStr.IsEmpty())
		{
			return MakeToolError(TEXT("add_widget requires 'widget_class'."));
		}
		if (!Args->TryGetStringField(TEXT("widget_name"), WidgetName) || WidgetName.IsEmpty())
		{
			return MakeToolError(TEXT("add_widget requires 'widget_name'."));
		}

		UClass* WidgetClass = ResolveWidgetClass(WidgetClassStr);
		if (!WidgetClass || WidgetClass->HasAnyClassFlags(CLASS_Abstract))
		{
			return MakeToolError(FString::Printf(TEXT("Invalid or abstract widget class '%s'."), *WidgetClassStr));
		}

		UWidget* NewWidget = WidgetBP->WidgetTree->ConstructWidget<UWidget>(WidgetClass, FName(*WidgetName));
		if (!NewWidget)
		{
			return MakeToolError(FString::Printf(TEXT("Failed to construct widget '%s'."), *WidgetName));
		}

		bool bIsVariable = true;
		Args->TryGetBoolField(TEXT("is_variable"), bIsVariable);
		NewWidget->bIsVariable = bIsVariable;

		FString ParentName;
		Args->TryGetStringField(TEXT("parent_name"), ParentName);
		UWidget* ParentWidget = ParentName.IsEmpty()
			? WidgetBP->WidgetTree->RootWidget.Get()
			: WidgetBP->WidgetTree->FindWidget(FName(*ParentName));

		if (!ParentWidget && !WidgetBP->WidgetTree->RootWidget)
		{
			WidgetBP->WidgetTree->RootWidget = NewWidget;
		}
		else if (UPanelWidget* ParentPanel = Cast<UPanelWidget>(ParentWidget))
		{
			ParentPanel->Modify();
			ParentPanel->AddChild(NewWidget);
		}
		else
		{
			return MakeToolError(FString::Printf(TEXT("Parent widget '%s' is missing or not a UPanelWidget."), *ParentName));
		}

		if (Args->HasTypedField<EJson::Object>(TEXT("slot_properties")))
		{
			ApplyWidgetSlotProperties(NewWidget->Slot, Args->GetObjectField(TEXT("slot_properties")));
		}

		if (Args->HasTypedField<EJson::Object>(TEXT("properties")))
		{
			ApplyObjectProperties(NewWidget, Args->GetObjectField(TEXT("properties")), AppliedProps, PropErrors);
		}

		Payload->SetStringField(TEXT("widgetName"), NewWidget->GetName());
		Payload->SetStringField(TEXT("widgetClass"), NewWidget->GetClass()->GetPathName());
	}
	else if (Action.Equals(TEXT("remove_widget"), ESearchCase::IgnoreCase))
	{
		FString WidgetName;
		if (!Args->TryGetStringField(TEXT("widget_name"), WidgetName) || WidgetName.IsEmpty())
		{
			return MakeToolError(TEXT("remove_widget requires 'widget_name'."));
		}
		UWidget* TargetWidget = WidgetBP->WidgetTree->FindWidget(FName(*WidgetName));
		if (!TargetWidget)
		{
			return MakeToolError(FString::Printf(TEXT("Widget '%s' not found."), *WidgetName));
		}
		WidgetBP->WidgetTree->RemoveWidget(TargetWidget);
		Payload->SetStringField(TEXT("removedWidget"), WidgetName);
	}
	else if (Action.Equals(TEXT("set_widget_properties"), ESearchCase::IgnoreCase))
	{
		FString WidgetName;
		if (!Args->TryGetStringField(TEXT("widget_name"), WidgetName) || WidgetName.IsEmpty())
		{
			return MakeToolError(TEXT("set_widget_properties requires 'widget_name'."));
		}
		UWidget* TargetWidget = WidgetBP->WidgetTree->FindWidget(FName(*WidgetName));
		if (!TargetWidget)
		{
			return MakeToolError(FString::Printf(TEXT("Widget '%s' not found."), *WidgetName));
		}
		TargetWidget->Modify();

		bool bIsVariable = TargetWidget->bIsVariable;
		if (Args->TryGetBoolField(TEXT("is_variable"), bIsVariable))
		{
			TargetWidget->bIsVariable = bIsVariable;
		}
		if (Args->HasTypedField<EJson::Object>(TEXT("slot_properties")))
		{
			ApplyWidgetSlotProperties(TargetWidget->Slot, Args->GetObjectField(TEXT("slot_properties")));
		}
		if (Args->HasTypedField<EJson::Object>(TEXT("properties")))
		{
			ApplyObjectProperties(TargetWidget, Args->GetObjectField(TEXT("properties")), AppliedProps, PropErrors);
		}
		Payload->SetStringField(TEXT("widgetName"), TargetWidget->GetName());
	}
	else
	{
		return MakeToolError(FString::Printf(TEXT("Unsupported edit_widget_tree action '%s'."), *Action));
	}

	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(WidgetBP);
	if (bCompile)
	{
		FKismetEditorUtilities::CompileBlueprint(WidgetBP);
		AppendBlueprintCompileReport(WidgetBP, Payload);
	}
	WidgetBP->MarkPackageDirty();

	TArray<TSharedPtr<FJsonValue>> AppliedArr;
	for (const FString& P : AppliedProps) AppliedArr.Add(MakeShared<FJsonValueString>(P));
	Payload->SetArrayField(TEXT("appliedProperties"), AppliedArr);

	if (PropErrors.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> ErrArr;
		for (const FString& E : PropErrors) ErrArr.Add(MakeShared<FJsonValueString>(E));
		Payload->SetArrayField(TEXT("propertyWarnings"), ErrArr);
	}

	return MakeToolSuccess(Payload);
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteManageAsset(const TSharedPtr<FJsonObject>& Args)
{
	using namespace UnrealMCPToolHelpers;

	FString Action;
	if (!Args->TryGetStringField(TEXT("action"), Action) || Action.IsEmpty())
	{
		return MakeToolError(TEXT("Missing required parameter 'action'."));
	}

	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetStringField(TEXT("action"), Action);

	if (Action.Equals(TEXT("find"), ESearchCase::IgnoreCase))
	{
		FString Query, ClassFilter;
		FString PathPrefix = TEXT("/Game");
		double LimitNum = 100.0;
		Args->TryGetStringField(TEXT("query"), Query);
		Args->TryGetStringField(TEXT("path_prefix"), PathPrefix);
		Args->TryGetStringField(TEXT("class_filter"), ClassFilter);
		Args->TryGetNumberField(TEXT("limit"), LimitNum);
		const int32 SafeLimit = FMath::Clamp(static_cast<int32>(LimitNum), 1, 1000);

		FAssetRegistryModule& AssetRegistryModule =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
		IAssetRegistry& AssetRegistry = AssetRegistryModule.Get();

		FARFilter Filter;
		Filter.PackagePaths.Add(FName(*PathPrefix));
		Filter.bRecursivePaths = true;

		TArray<FAssetData> Assets;
		AssetRegistry.GetAssets(Filter, Assets);

		TArray<TSharedPtr<FJsonValue>> MatchesArr;
		for (const FAssetData& AssetData : Assets)
		{
			const FString NameStr = AssetData.AssetName.ToString();
			const FString ClassStr = AssetData.AssetClassPath.GetAssetName().ToString();
			if (!Query.IsEmpty() && !NameStr.Contains(Query, ESearchCase::IgnoreCase))
			{
				continue;
			}
			if (!ClassFilter.IsEmpty() && !ClassStr.Contains(ClassFilter, ESearchCase::IgnoreCase))
			{
				continue;
			}

			TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("name"), NameStr);
			Item->SetStringField(TEXT("path"), AssetData.GetObjectPathString());
			Item->SetStringField(TEXT("class"), ClassStr);
			MatchesArr.Add(MakeShared<FJsonValueObject>(Item));

			if (MatchesArr.Num() >= SafeLimit)
			{
				break;
			}
		}
		Payload->SetNumberField(TEXT("returnedCount"), MatchesArr.Num());
		Payload->SetArrayField(TEXT("assets"), MatchesArr);
		return MakeToolSuccess(Payload);
	}

	if (Action.Equals(TEXT("save"), ESearchCase::IgnoreCase))
	{
		bool bAllDirty = false;
		Args->TryGetBoolField(TEXT("all_dirty"), bAllDirty);
		if (bAllDirty)
		{
			const bool bSaved = UEditorLoadingAndSavingUtils::SaveDirtyPackages(true, true);
			Payload->SetBoolField(TEXT("saved"), bSaved);
			Payload->SetBoolField(TEXT("allDirty"), true);
			return bSaved ? MakeToolSuccess(Payload) : MakeToolError(TEXT("SaveDirtyPackages failed or was canceled."));
		}

		FString AssetPath;
		if (!Args->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return MakeToolError(TEXT("save requires 'asset_path' or 'all_dirty: true'."));
		}
		UObject* AssetObject = StaticLoadObject(UObject::StaticClass(), nullptr, *AssetPath);
		if (!AssetObject)
		{
			return MakeToolError(FString::Printf(TEXT("Failed to load asset '%s'."), *AssetPath));
		}
		UPackage* Pkg = AssetObject->GetPackage();
		if (!Pkg)
		{
			return MakeToolError(TEXT("Asset has no owning package."));
		}
		const bool bSaved = UEditorLoadingAndSavingUtils::SavePackages({ Pkg }, false);
		Payload->SetStringField(TEXT("assetPath"), AssetObject->GetPathName());
		Payload->SetBoolField(TEXT("saved"), bSaved);
		return bSaved ? MakeToolSuccess(Payload) : MakeToolError(FString::Printf(TEXT("Failed to save package '%s'."), *Pkg->GetName()));
	}

	if (Action.Equals(TEXT("compile"), ESearchCase::IgnoreCase))
	{
		FString AssetPath;
		if (!Args->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
		{
			return MakeToolError(TEXT("compile requires 'asset_path'."));
		}
		UObject* AssetObject = StaticLoadObject(UObject::StaticClass(), nullptr, *AssetPath);
		if (!AssetObject)
		{
			return MakeToolError(FString::Printf(TEXT("Failed to load asset '%s'."), *AssetPath));
		}
		if (UBlueprint* Blueprint = Cast<UBlueprint>(AssetObject))
		{
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
			AppendBlueprintCompileReport(Blueprint, Payload);
			Payload->SetStringField(TEXT("assetPath"), Blueprint->GetPathName());
			return MakeToolSuccess(Payload);
		}
		if (UMaterial* Material = Cast<UMaterial>(AssetObject))
		{
			UMaterialEditingLibrary::RecompileMaterial(Material);
			Payload->SetStringField(TEXT("assetPath"), Material->GetPathName());
			Payload->SetStringField(TEXT("compileStatus"), TEXT("UpToDate"));
			return MakeToolSuccess(Payload);
		}
		return MakeToolError(FString::Printf(TEXT("Asset '%s' is not a Blueprint or Material."), *AssetPath));
	}

	return MakeToolError(FString::Printf(TEXT("Unsupported manage_asset action '%s'."), *Action));
}

FMCPToolResult FUnrealMCPToolExecutor::ExecuteEditorCommand(const TSharedPtr<FJsonObject>& Args)
{
	using namespace UnrealMCPToolHelpers;

	FString CommandType;
	FString Command;
	if (!Args->TryGetStringField(TEXT("type"), CommandType) ||
		!Args->TryGetStringField(TEXT("command"), Command) ||
		Command.IsEmpty())
	{
		return MakeToolError(TEXT("Parameters 'type' and 'command' are required."));
	}

	const UUnrealMCPSettings* Settings = GetDefault<UUnrealMCPSettings>();
	FScopedTransaction Transaction(FText::FromString(TEXT("UnrealMCP: Execute Editor Command")));

	TSharedPtr<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetStringField(TEXT("type"), CommandType);
	Payload->SetStringField(TEXT("command"), Command);

	if (CommandType.Equals(TEXT("console"), ESearchCase::IgnoreCase))
	{
		if (Settings && !Settings->bAllowConsoleExecution)
		{
			return MakeToolError(TEXT("Console command execution is disabled in UnrealMCP Settings."));
		}

		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!GEditor || !World)
		{
			return MakeToolError(TEXT("GEditor or active World is unavailable."));
		}

		FStringOutputDevice OutputDevice;
		const bool bHandled = GEditor->Exec(World, *Command, OutputDevice);
		Payload->SetBoolField(TEXT("handled"), bHandled);
		Payload->SetStringField(TEXT("output"), OutputDevice);
		return MakeToolSuccess(Payload);
	}

	if (CommandType.Equals(TEXT("python"), ESearchCase::IgnoreCase))
	{
		if (Settings && !Settings->bAllowPythonExecution)
		{
			return MakeToolError(TEXT("Python execution is disabled in UnrealMCP Settings."));
		}

		IPythonScriptPlugin* PythonPlugin = IPythonScriptPlugin::Get();
		if (!PythonPlugin || !PythonPlugin->IsPythonAvailable())
		{
			return MakeToolError(TEXT("PythonScriptPlugin is not available or Python is disabled."));
		}

		FPythonCommandEx PythonCmd;
		PythonCmd.Command = Command;
		PythonCmd.ExecutionMode = Command.Contains(TEXT("\n"))
			? EPythonCommandExecutionMode::ExecuteFile
			: EPythonCommandExecutionMode::ExecuteStatement;
		PythonCmd.FileExecutionScope = EPythonFileExecutionScope::Public;

		const bool bSuccess = PythonPlugin->ExecPythonCommandEx(PythonCmd);
		Payload->SetBoolField(TEXT("executed"), bSuccess);
		Payload->SetStringField(TEXT("commandResult"), PythonCmd.CommandResult);

		TArray<TSharedPtr<FJsonValue>> LogsArr;
		for (const FPythonLogOutputEntry& Entry : PythonCmd.LogOutput)
		{
			TSharedPtr<FJsonObject> LogEntryObj = MakeShared<FJsonObject>();
			LogEntryObj->SetStringField(TEXT("output"), Entry.Output);
			LogsArr.Add(MakeShared<FJsonValueObject>(LogEntryObj));
		}
		Payload->SetArrayField(TEXT("logs"), LogsArr);

		if (!bSuccess)
		{
			return MakeToolError(FString::Printf(TEXT("Python execution failed: %s"), *PythonCmd.CommandResult));
		}
		return MakeToolSuccess(Payload);
	}

	return MakeToolError(FString::Printf(TEXT("Unsupported command type '%s'. Expected 'console' or 'python'."), *CommandType));
}
