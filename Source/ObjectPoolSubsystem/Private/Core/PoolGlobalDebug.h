#pragma once

#include "CoreMinimal.h"

static bool ParseDebugFlag(const FString& Entry, FString& OutKey, bool& OutValue)
{
	FString Left;
	FString Right;
	if (!Entry.Split(TEXT("="), &Left, &Right))
	{
		return false;
	}

	Left = Left.TrimStartAndEnd();
	Right = Right.TrimStartAndEnd();
	if (Left.IsEmpty() || Right.IsEmpty())
	{
		return false;
	}

	if (Right.Equals(TEXT("true"), ESearchCase::IgnoreCase) || Right == TEXT("1"))
	{
		OutKey = Left;
		OutValue = true;
		return true;
	}
	if (Right.Equals(TEXT("false"), ESearchCase::IgnoreCase) || Right == TEXT("0"))
	{
		OutKey = Left;
		OutValue = false;
		return true;
	}

	return false;
}

static bool IsGlobalDebugEnabled(FName Key, bool bDefaultEnabled)
{
	if (Key.IsNone() || !GConfig)
	{
		return bDefaultEnabled;
	}

	TArray<FString> Flags;
	static const TCHAR* Section = TEXT("/Script/PortalGames.GlobalDebugSettings");
	if (!GConfig->GetArray(Section, TEXT("DebugFlags"), Flags, GGameIni))
	{
		return bDefaultEnabled;
	}

	const FString KeyStr = Key.ToString();
	for (const FString& Entry : Flags)
	{
		FString ParsedKey;
		bool ParsedValue = bDefaultEnabled;
		if (ParseDebugFlag(Entry, ParsedKey, ParsedValue) &&
			ParsedKey.Equals(KeyStr, ESearchCase::IgnoreCase))
		{
			return ParsedValue;
		}
	}

	return bDefaultEnabled;
}
