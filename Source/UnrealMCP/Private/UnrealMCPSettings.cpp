// Copyright Epic Games, Inc. All Rights Reserved.

#include "UnrealMCPSettings.h"

UUnrealMCPSettings::UUnrealMCPSettings()
{
}

FName UUnrealMCPSettings::GetCategoryName() const
{
	return TEXT("Plugins");
}

FName UUnrealMCPSettings::GetSectionName() const
{
	return TEXT("UnrealMCP");
}
