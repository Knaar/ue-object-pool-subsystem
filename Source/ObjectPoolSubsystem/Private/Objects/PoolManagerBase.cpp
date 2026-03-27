
#include "Objects/PoolManagerBase.h"

#include "Kismet/KismetSystemLibrary.h"
#include "ObjectPoolSubsystem/Public/Interfaces/IPoolableActor.h"
#include "Core/PoolGlobalDebug.h"

DEFINE_LOG_CATEGORY(PoolManagerLog);

namespace
{
	struct FPoolManagerLogScope
	{
		UPoolManagerBase* Self = nullptr;
		const TCHAR* Name = nullptr;

		FPoolManagerLogScope(UPoolManagerBase* InSelf, const TCHAR* InName)
			: Self(InSelf), Name(InName)
		{
			if (Self && Name)
			{
				Self->LogVerbose(FString::Printf(TEXT("%s enter"), Name));
			}
		}

		~FPoolManagerLogScope()
		{
			if (Self && Name)
			{
				Self->LogVerbose(FString::Printf(TEXT("%s exit"), Name));
			}
		}
	};
}

UPoolManagerBase::UPoolManagerBase(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer) {}

UWorld* UPoolManagerBase::GetWorld() const
{
	FPoolManagerLogScope LogScope(const_cast<UPoolManagerBase*>(this), TEXT("GetWorld"));
	if (WorldPtr.IsValid())
	{
		return WorldPtr.Get();
	}
	return UObject::GetWorld();
}

AActor* UPoolManagerBase::Acquire(TSubclassOf<AActor> InActorClass, const FTransform& InTransform, bool bAutoActivate, bool SpawnOnlyFromPool, FString& OutError)
{
	FPoolManagerLogScope LogScope(this, TEXT("Acquire"));
	if (!GetWorld() || !InActorClass)
		return nullptr;

	TScriptInterface<IIPoolableActor> entry;
	AActor* instance = nullptr;

	bool bFromPool = false;
	if (InactiveInterfaces.Num() > 0)
	{
		entry = InactiveInterfaces.Pop(EAllowShrinking::No);
		instance = Cast<AActor>(entry.GetObject());
		bFromPool = true;
	}

	if (!instance && (SpawnOnlyFromPool == false))
	{
		instance = MakeActorOfClass(InActorClass);
		if (!instance || !instance->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
		{
			if (instance)
				instance->Destroy();
			return nullptr;
		}
		entry.SetObject(instance);
		entry.SetInterface(static_cast<IIPoolableActor*>(instance->GetInterfaceAddress(UIPoolableActor::StaticClass())));

		OutError = FString::Printf(TEXT("Class '%s' spawned not from the pool"), *InActorClass->GetName());

		ActiveInterfaces.Add(entry);
		ActivateActor(instance, InTransform, bAutoActivate);
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolManagerLog, Log, TEXT("[PoolManager] Acquire Class=%s Actor=%s fromPool=0 (new)"), *GetNameSafe(InActorClass), *GetNameSafe(instance));
		return instance;
	}
		
	if (!instance && SpawnOnlyFromPool)
	{
		OutError = FString::Printf(TEXT("Class '%s' didn't spawn because the pool was empty."), *InActorClass->GetName());
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolManagerLog, Log, TEXT("[PoolManager] Acquire Class=%s failed pool empty"), *GetNameSafe(InActorClass));
		return nullptr;
	}

	ActiveInterfaces.Add(entry);
	ActivateActor(instance, InTransform, bAutoActivate);
	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolManagerLog, Log, TEXT("[PoolManager] Acquire Class=%s Actor=%s fromPool=1"), *GetNameSafe(InActorClass), *GetNameSafe(instance));
	return instance;
}
bool UPoolManagerBase::Init(UWorld* InWorld)
{
	FPoolManagerLogScope LogScope(this, TEXT("Init"));
	if (!InWorld)
	{
		return false;
	}

	WorldPtr = InWorld;
	InactiveInterfaces.Reset();
	ActiveInterfaces.Reset();

	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolManagerLog, Log, TEXT("[PoolManager] Init Class=%s PrewarmCount=%d"), *GetNameSafe(GetManagedActorClass()), PrewarmCount);
	if (PrewarmCount > 0)
		Prewarm(nullptr, PrewarmCount);
	
	return true;
}

AActor* UPoolManagerBase::MakeActorOfClass(TSubclassOf<AActor> InClass)
{
	FPoolManagerLogScope LogScope(this, TEXT("MakeActorOfClass"));
	UWorld* World = GetWorld();
	if (!World) return nullptr;
	
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	FTransform spawnTransform = FTransform::Identity;
	FVector currentLocation{};
	currentLocation = spawnTransform.GetLocation();
	currentLocation.Z -= 500.0f;
	spawnTransform.SetLocation(currentLocation);

	AActor* NewActor = World->SpawnActor<AActor>(InClass, spawnTransform, Params);
	ActorsInPool.AddUnique(NewActor);
	return NewActor;
}

void UPoolManagerBase::ClearMemory()
{
	FPoolManagerLogScope LogScope(this, TEXT("ClearMemory"));
	if (UWorld* world = GetWorld())
	{
		world->GetTimerManager().ClearTimer(PrewarmTimer);
	}
	PrewarmRemaining = 0;
	
	auto InactiveInterfacesTemp = InactiveInterfaces;
	auto ActiveInterfacesTemp = ActiveInterfaces;
	for (const TScriptInterface<IIPoolableActor>& it : InactiveInterfacesTemp)
	{
		if (UObject* Obj = it.GetObject(); IsValid(Obj))
		{
			if (Obj->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
			{
				IIPoolableActor::Execute_OnPooledDeactivated(Obj);
			}
			if (AActor* Act = Cast<AActor>(Obj))
			{
				Act->Destroy();
			}
		}
	}
	for (const TScriptInterface<IIPoolableActor>& it : ActiveInterfacesTemp)
	{
		if (UObject* Obj = it.GetObject(); IsValid(Obj))
		{
			if (Obj->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
			{
				IIPoolableActor::Execute_OnPooledDeactivated(Obj);
			}
			if (AActor* Act = Cast<AActor>(Obj))
			{
				Act->Destroy();
			}
		}
	}
	InactiveInterfaces.Empty();
	ActiveInterfaces.Empty();
	ActorsInPool.Empty();
}

bool UPoolManagerBase::Owns(AActor* InActor) const
{
	FPoolManagerLogScope LogScope(const_cast<UPoolManagerBase*>(this), TEXT("Owns"));
	if (!InActor) return false;

	for (const TScriptInterface<IIPoolableActor>& entry : ActiveInterfaces)
	{
		if (entry.GetObject() == InActor)
				return true;
	}
	for (const TScriptInterface<IIPoolableActor>& entry : InactiveInterfaces)
	{
		if (entry.GetObject() == InActor)
			return true;
	}
	return false;
}

AActor* UPoolManagerBase::AcquireBP(const FTransform& InTransform, bool bAutoActivate)
{
	FPoolManagerLogScope LogScope(this, TEXT("AcquireBP"));
	return Acquire<AActor>(InTransform, bAutoActivate);
}

void UPoolManagerBase::ActivateActor(AActor* InActor, const FTransform& InTransform, bool bAutoActivate)
{
	FPoolManagerLogScope LogScope(this, TEXT("ActivateActor"));
	if (!InActor)
	{
		return;
	}

	InActor->SetActorTransform(InTransform, false, nullptr, ETeleportType::TeleportPhysics);
	if (InActor->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
	{
		IIPoolableActor::Execute_OnPooledActivated(InActor, InTransform, bAutoActivate);
	}
	else
	{
		InActor->SetActorHiddenInGame(false);
		InActor->SetActorEnableCollision(true);
		InActor->SetActorTickEnabled(true);
	}
}

void UPoolManagerBase::DeactivateActor(AActor* InActor)
{
	FPoolManagerLogScope LogScope(this, TEXT("DeactivateActor"));
	if (!InActor)
	{
		return;
	}

	if (InActor->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
	{
		IIPoolableActor::Execute_OnPooledDeactivated(InActor);
	}
	else
	{
		InActor->SetActorHiddenInGame(true);
		InActor->SetActorEnableCollision(false);
		InActor->SetActorTickEnabled(false);
	}
}

void UPoolManagerBase::DeactivateAllActors()
{
	FPoolManagerLogScope LogScope(this, TEXT("DeactivateAllActors"));
	if (ActiveInterfaces.Num() == 0) return;

	TArray<AActor*> toRelease;
	toRelease.Reserve(ActiveInterfaces.Num());

	for (const TScriptInterface<IIPoolableActor>& it : ActiveInterfaces)
	{
		if (AActor* actor = Cast<AActor>(it.GetObject()))
		{
			toRelease.Add(actor);
		}
	}

	for (AActor* actor : toRelease)
	{
		Release(actor);
	}
}

void UPoolManagerBase::PutNewActorIntoPoolSilent(AActor* InActor)
{
	FPoolManagerLogScope LogScope(this, TEXT("PutNewActorIntoPoolSilent"));
	if (!InActor) return;

	// базовое "пуловое" состояние, без OnPooledDeactivated
	InActor->SetActorHiddenInGame(true);
	InActor->SetActorEnableCollision(false);
	InActor->SetActorTickEnabled(false);
}

void UPoolManagerBase::ReleaseBP(AActor* InActorToRelease)
{
	FPoolManagerLogScope LogScope(this, TEXT("ReleaseBP"));
	if (!InActorToRelease)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolManagerLog, Log, TEXT("[PoolManager] ReleaseBP ignored null"));
		return;
	}
	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolManagerLog, Log, TEXT("[PoolManager] ReleaseBP Actor=%s Class=%s -> pool"), *GetNameSafe(InActorToRelease), *GetNameSafe(InActorToRelease->GetClass()));
	Release(InActorToRelease);
}

void UPoolManagerBase::Prewarm(AActor* /*InActor*/, int32 InCount)
{
	FPoolManagerLogScope LogScope(this, TEXT("Prewarm"));
	if (!GetWorld() || InCount <= 0)
	{
		return;
	}

	constexpr int32 kMaxPerTick = 100;

	if (InCount <= kMaxPerTick)
	{
		PrewarmImmediate(InCount);
	}
	else
	{
		PrewarmThrottled(InCount, kMaxPerTick, 1.f);
	}
}

void UPoolManagerBase::PrewarmImmediate(int32 InCount)
{
	FPoolManagerLogScope LogScope(this, TEXT("PrewarmImmediate"));
	if (!GetWorld() || InCount <= 0)
	{
		return;
	}

	for (int32 i = 0; i < InCount; ++i)
	{
		AActor* actor = MakeActor();
		if (!actor)
		{
			continue;
		}

		//DeactivateActor(actor);
		PutNewActorIntoPoolSilent(actor);

		TScriptInterface<IIPoolableActor> Entry;
		Entry.SetObject(actor);
		if (actor->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
		{
			Entry.SetInterface(static_cast<IIPoolableActor*>(
				actor->GetInterfaceAddress(UIPoolableActor::StaticClass())));
			IIPoolableActor::Execute_OnReturnedToPool(actor);
		}
		else
		{
			Entry.SetInterface(nullptr);
		}
		InactiveInterfaces.Add(Entry);
		OnActorReleasedDelegate.Broadcast(actor);
	}
}

void UPoolManagerBase::PrewarmThrottled(int32 InCount, int32 InMaxPerTick, float InInterval)
{
	FPoolManagerLogScope LogScope(this, TEXT("PrewarmThrottled"));
	if (!GetWorld() || InCount <= 0)
	{
		return;
	}

	PrewarmRemaining += InCount;
	PrewarmBatchSize = FMath::Max(1, InMaxPerTick);

	FTimerManager& timerManager = GetWorld()->GetTimerManager();
	if (!timerManager.IsTimerActive(PrewarmTimer))
	{
		timerManager.SetTimer(
			PrewarmTimer, this, &UPoolManagerBase::PrewarmTick,
			FMath::Max(0.f, InInterval), /*bLoop=*/true);
	}
}

void UPoolManagerBase::PrewarmTick()
{
	FPoolManagerLogScope LogScope(this, TEXT("PrewarmTick"));
	UWorld* world = GetWorld();
	if (!world || PrewarmRemaining <= 0)
	{
		if (world)
		{
			world->GetTimerManager().ClearTimer(PrewarmTimer);
		}
		return;
	}

	const int32 toSpawn = FMath::Min(PrewarmBatchSize, PrewarmRemaining);
	for (int32 i = 0; i < toSpawn; ++i)
	{
		AActor* actor = MakeActor();
		if (!actor)
		{
			continue;
		}

		//DeactivateActor(actor);
		PutNewActorIntoPoolSilent(actor);

		TScriptInterface<IIPoolableActor> entry;
		entry.SetObject(actor);
		if (actor->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
		{
			entry.SetInterface(static_cast<IIPoolableActor*>(
				actor->GetInterfaceAddress(UIPoolableActor::StaticClass())));
			IIPoolableActor::Execute_OnReturnedToPool(actor);
		}
		else
		{
			entry.SetInterface(nullptr);
		}
		OnActorReleasedDelegate.Broadcast(actor);
		InactiveInterfaces.Add(entry);
	}

	PrewarmRemaining -= toSpawn;
	if (PrewarmRemaining <= 0)
	{
		world->GetTimerManager().ClearTimer(PrewarmTimer);
	}
}

AActor* UPoolManagerBase::MakeActor_Implementation()
{
	FPoolManagerLogScope LogScope(this, TEXT("MakeActor_Implementation"));
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	
	TSubclassOf<AActor> ClassToSpawn = ActorClass;
	const FTransform spawnTransform(FRotator(), FVector(0, 0, -10000), FVector(1));
	AActor* NewActor = World->SpawnActor<AActor>(ClassToSpawn, spawnTransform, Params);
	ActorsInPool.AddUnique(NewActor);
	
	// UKismetSystemLibrary::PrintString(
	// 			this,
	// 			FString::Printf(TEXT("[Pool] Spawned")),true,true,	FLinearColor::Green,1.5f);
	//
	return NewActor;
}
void UPoolManagerBase::StartDecayTimer()
{
	FPoolManagerLogScope LogScope(this, TEXT("StartDecayTimer"));
	if (!bAutoDecay || DecayDelay <= 0.f) return;
	if (InactiveInterfaces.Num() == 0) return;
	
	UWorld* world = GetWorld();
	if (!world) return;
	
	{
		const FString msg = FString::Printf(
			TEXT("[Decay] Timer started. Inactive: %d, Delay: %.2fs"),
			InactiveInterfaces.Num(), DecayDelay);
		LogNoPoolSuggestion(msg);
	}

	FTimerManager& tm = world->GetTimerManager();
	tm.ClearTimer(DecayTimer);
	tm.SetTimer(DecayTimer, this, &UPoolManagerBase::OnDecayTimer, DecayDelay, false);
}

void UPoolManagerBase::StopDecayTimer()
{
	FPoolManagerLogScope LogScope(this, TEXT("StopDecayTimer"));
	if (UWorld* world = GetWorld())
	{
		world->GetTimerManager().ClearTimer(DecayTimer);
		
		{
			const FString msg = FString::Printf(
				TEXT("[Decay] Timer stopped. Inactive: %d"),
				InactiveInterfaces.Num());
			LogNoPoolSuggestion(msg);
		}
	}
}

void UPoolManagerBase::OnDecayTimer()
{
	FPoolManagerLogScope LogScope(this, TEXT("OnDecayTimer"));
	{
		const FString msg = FString::Printf(
			TEXT("[Decay] Timer fired. Inactive before removal: %d"),
			InactiveInterfaces.Num());
		LogNoPoolSuggestion(msg);
	}
	InactiveUpdate_RemoveLast();
}

bool UPoolManagerBase::InactiveUpdate_Pop(TScriptInterface<IIPoolableActor>& OutEntry)
{
	FPoolManagerLogScope LogScope(this, TEXT("InactiveUpdate_Pop"));
	const int32 was = InactiveInterfaces.Num();
	if (was == 0) return false;

	OutEntry = InactiveInterfaces.Pop(EAllowShrinking::No);
	const int32 now = was - 1;
	
	{
		const FString msg = FString::Printf(
		TEXT("[Inactive] Pop. Issued one from inactive. Was: %d -> Now: %d. Actor: '%s'"),
			was, now, *GetNameSafe(OutEntry.GetObject()));
		LogNoPoolSuggestion(msg);
	}

	StartDecayTimer();
	return true;
}

void UPoolManagerBase::InactiveUpdate_Add(const TScriptInterface<IIPoolableActor>& InEntry)
{
	FPoolManagerLogScope LogScope(this, TEXT("InactiveUpdate_Add"));
	UObject* obj = InEntry.GetObject();
	if (!obj) return;

	const int32 dup = InactiveInterfaces.IndexOfByPredicate(
		[obj](const TScriptInterface<IIPoolableActor>& e){ return e.GetObject() == obj; });

	if (dup != INDEX_NONE)
	{
		const FString msg = FString::Printf(
			TEXT("[Inactive] Duplicate. '%s' is already in inactive. Inactive: %d"),
			*GetNameSafe(obj), InactiveInterfaces.Num());
		LogNoPoolSuggestion(msg);
		return;
	}

	// Лимит пула: лишних уничтожаем
	if (MaxPoolSize > 0 && InactiveInterfaces.Num() >= MaxPoolSize)
	{
		if (AActor* actor = Cast<AActor>(obj))
		{
			actor->Destroy();
			ActorsInPool.Remove(actor);
		}
		LogNoPoolSuggestion(FString::Printf(
			TEXT("[Inactive] Pool full (max=%d). Destroyed '%s' instead of returning."),
			MaxPoolSize, *GetNameSafe(obj)));
		return;
	}

	const int32 was = InactiveInterfaces.Num();
	InactiveInterfaces.Add(InEntry);
	const int32 now = InactiveInterfaces.Num();

	LogNoPoolSuggestion(FString::Printf(
		TEXT("[Inactive] Add. '%s' returned to inactive. Was: %d -> Now: %d. Timer re-armed (%.2fs)"),
		*GetNameSafe(obj), was, now, DecayDelay));

	StartDecayTimer();
}

bool UPoolManagerBase::InactiveUpdate_RemoveLast()
{
	FPoolManagerLogScope LogScope(this, TEXT("InactiveUpdate_RemoveLast"));
	const int32 was = InactiveInterfaces.Num();
	if (was == 0) return false;

	const int32 idx = was - 1;
	TScriptInterface<IIPoolableActor> entry = InactiveInterfaces[idx];
	InactiveInterfaces.RemoveAt(idx, 1, EAllowShrinking::No);

	UObject* obj = entry.GetObject();
	AActor* actor = Cast<AActor>(obj);
	if (actor)
	{
		actor->Destroy();
		ActorsInPool.Remove(actor);
	}

	const int32 now = InactiveInterfaces.Num();

	{
		const FString msg = FString::Printf(
			TEXT("[Inactive] RemoveLast. Removed and destroyed: '%s'. Was: %d -> Now: %d"),
			*GetNameSafe(actor), was, now);
		LogNoPoolSuggestion(msg);
	}

	if (now > 0)
	{
		{
			const FString msg = FString::Printf(
				TEXT("[Decay] Timer re-armed. Inactive: %d, Delay: %.2fs"),
				now, DecayDelay);
			LogNoPoolSuggestion(msg);
		}
		StartDecayTimer();
	}
	else
	{
		StopDecayTimer();
	}
	return true;
}

void UPoolManagerBase::LogNoPoolSuggestion(const FString& InText)
{
	if (IsGlobalDebugEnabled(DebugKey, true))
	{
		UE_LOG(PoolManagerLog, Log, TEXT("[UPoolManagerBase] %s"), *InText);
	}
}

void UPoolManagerBase::LogVerbose(const FString& InText)
{
	if (IsGlobalDebugEnabled(VerboseDebugKey, false))
	{
		UE_LOG(PoolManagerLog, Log, TEXT("[UPoolManagerBase] %s"), *InText);
	}
}
