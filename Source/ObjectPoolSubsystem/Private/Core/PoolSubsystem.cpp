#include "Core/PoolSubsystem.h"
#include "Core/PoolReplicationBridge.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "Objects/PoolManagerBase.h"
#include "Core/PoolGlobalDebug.h"
#include "TimerManager.h"

DEFINE_LOG_CATEGORY(PoolSubsystemsLog);

namespace
{
	static const TCHAR* BridgeLogRole(UWorld* W)
	{
		return W && W->GetNetMode() == NM_Client ? TEXT("[CLIENT]") : TEXT("[SERVER]");
	}
	struct FPoolSubsystemLogScope
	{
		UPoolSubsystem* Self = nullptr;
		const TCHAR* Name = nullptr;

		FPoolSubsystemLogScope(UPoolSubsystem* InSelf, const TCHAR* InName)
			: Self(InSelf), Name(InName)
		{
			if (Self && Name)
			{
				Self->LogVerbose(FString::Printf(TEXT("%s enter"), Name));
			}
		}

		~FPoolSubsystemLogScope()
		{
			if (Self && Name)
			{
				Self->LogVerbose(FString::Printf(TEXT("%s exit"), Name));
			}
		}
	};
}

static UPoolManagerBase* FindPoolByActorClassInMap(
	TMap<TSubclassOf<UPoolManagerBase>, UPoolManagerBase*>& Map,
	TSubclassOf<AActor> ActorClass)
{
	for (TTuple<TSubclassOf<UPoolManagerBase>, UPoolManagerBase*>& It : Map)
	{
		if (UPoolManagerBase* Pool = It.Value; IsValid(Pool) && Pool->GetManagedActorClass() == ActorClass)
		{
			return Pool;
		}
	}
	return nullptr;
}

template <typename KeyType>
static bool TryReturnToPool(
	const TMap<KeyType, UPoolManagerBase*>& Map,
	AActor* Actor)
{
	for (const auto& it : Map)
	{
		if (UPoolManagerBase* Pool = it.Value; IsValid(Pool) && Pool->Owns(Actor))
		{
			Pool->Release(Actor);
			return true;
		}
	}
	return false;
}

void UPoolSubsystem::LogNoPoolSuggestion(const FString& InText)
{
	if (IsGlobalDebugEnabled(DebugKey, true))
	{
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[UPoolSubsystem] %s"), *InText);
	}
}

void UPoolSubsystem::LogVerbose(const FString& InText)
{
	if (IsGlobalDebugEnabled(VerboseDebugKey, false))
	{
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[UPoolSubsystem] %s"), *InText);
	}
}

UPoolSubsystem::UPoolSubsystem() {}
UPoolSubsystem::~UPoolSubsystem() {}

void UPoolSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("Initialize"));
	Super::Initialize(Collection);

	UWorld* World = GetWorld();
	if (!IsValid(World) || !World->IsGameWorld())
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] Initialize SKIPPED: World invalid or not game world"), BridgeLogRole(World));
		return;
	}
	const bool bServer = (World->GetNetMode() == NM_DedicatedServer || World->GetAuthGameMode() != nullptr);
	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] Initialize World=%s NetMode=%d bServer=%d"), BridgeLogRole(World), *GetNameSafe(World), (int32)World->GetNetMode(), bServer ? 1 : 0);

	if (bServer)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] Initialize bServer=1 -> bridge on demand (GameMode/manual)"), BridgeLogRole(World));
		OnServerSpawnPooledRequested.AddUObject(this, &UPoolSubsystem::HandleServerSpawnPooledRequested);
	}
}

void UPoolSubsystem::Deinitialize()
{
	FPoolSubsystemLogScope LogScope(this, TEXT("Deinitialize"));
	SpawnedActorReplicationMode.Empty();
	OwnedReplicationBridges.Empty();
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(EnsureOwnedBridgesTimerHandle);
	}
	DeleteMap(ServerManagerPools);
	DeleteMap(ClientManagerPools);
	DeleteMap(ServerRuntimePools);
	DeleteMap(ClientRuntimePools);
	Super::Deinitialize();
}

void UPoolSubsystem::DeleteMap(TMap<TSubclassOf<UPoolManagerBase>, UPoolManagerBase*>& InMap)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("DeleteMap(ManagerClassKey)"));
	for (auto& it : InMap)
	{
		if (IsValid(it.Value))
		{
			it.Value->ClearMemory();
			it.Value->ConditionalBeginDestroy();
		}
	}
	InMap.Empty();
}

void UPoolSubsystem::DeleteMap(TMap<TSubclassOf<AActor>, UPoolManagerBase*>& InMap)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("DeleteMap(ActorClassKey)"));
	for (auto& it : InMap)
	{
		if (IsValid(it.Value))
		{
			it.Value->ClearMemory();
			it.Value->ConditionalBeginDestroy();
		}
	}
	InMap.Empty();
}

void UPoolSubsystem::ClearAllPools()
{
	FPoolSubsystemLogScope LogScope(this, TEXT("ClearAllPools"));
	DeleteMap(ServerManagerPools);
	DeleteMap(ClientManagerPools);
	DeleteMap(ServerRuntimePools);
	DeleteMap(ClientRuntimePools);
}

UPoolManagerBase* UPoolSubsystem::CreatePoolForActor(TSubclassOf<AActor> ActorClass, int32 PrewarmCount)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("CreatePoolForActor"));
	UWorld* world = GetWorld();
	if (!world || !*ActorClass) return nullptr;
	
	if (UPoolManagerBase** pool = ServerRuntimePools.Find(ActorClass))
	{
		LogVerbose(FString::Printf(TEXT("runtime pool hit (server): %s"), *GetNameSafe(ActorClass)));
		return *pool;
	}
	if (UPoolManagerBase** pool = ClientRuntimePools.Find(ActorClass))
	{
		LogVerbose(FString::Printf(TEXT("runtime pool hit (client): %s"), *GetNameSafe(ActorClass)));
		return *pool;
	}
	if (UPoolManagerBase* pool = FindPoolByActorClassInMap(ServerManagerPools, ActorClass))
	{
		LogVerbose(FString::Printf(TEXT("registered pool hit (server): %s"), *GetNameSafe(ActorClass)));
		return pool;
	}
	if (UPoolManagerBase* pool = FindPoolByActorClassInMap(ClientManagerPools, ActorClass))
	{
		LogVerbose(FString::Printf(TEXT("registered pool hit (client): %s"), *GetNameSafe(ActorClass)));
		return pool;
	}

	// создаём новый runtime-пул
	ENetMode netMode = world->GetNetMode();
	bool isServer = (netMode == NM_DedicatedServer) || (world->GetAuthGameMode() != nullptr);

	UPoolManagerBase* newPool = NewObject<UPoolManagerBase>(this, UPoolManagerBase::StaticClass());
	if (!newPool) return nullptr;

	newPool->SetManagedActorClass(ActorClass);
	newPool->SetPrewarmCount(PrewarmCount);
	if (!newPool->Init(world)) return nullptr;
	
	/*if (PrewarmCount > 0)
	{
		newPool->Prewarm(nullptr, PrewarmCount);
	}*/

	if (isServer)
	{
		ServerRuntimePools.Add(ActorClass, newPool);
	}
	if (netMode == NM_Client || netMode == NM_ListenServer)
	{
		ClientRuntimePools.Add(ActorClass, newPool);
	}

	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] CreatePoolForActor Class=%s prewarm=%d isServer=%d"), *GetNameSafe(ActorClass), PrewarmCount, isServer ? 1 : 0);
	LogNoPoolSuggestion(FString::Printf(TEXT("runtime pool created: %s (prewarm=%d)"), *GetNameSafe(ActorClass), PrewarmCount));
	return newPool;
}

UPoolManagerBase* UPoolSubsystem::RegisterServerPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("RegisterServerPoolByManagerClass"));
	if (!InManagerClass || !GetWorld())
		return nullptr;

	if (UPoolManagerBase** existing = ServerManagerPools.Find(InManagerClass))
		return *existing;

	UPoolManagerBase* newPool = NewObject<UPoolManagerBase>(this, InManagerClass);
	if (!newPool || !newPool->Init(GetWorld()))
		return nullptr;

	ServerManagerPools.Add(InManagerClass, newPool);
	return newPool;
}

UPoolManagerBase* UPoolSubsystem::RegisterClientPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("RegisterClientPoolByManagerClass"));
	if (!InManagerClass || !GetWorld())
		return nullptr;

	if (UPoolManagerBase** existing = ClientManagerPools.Find(InManagerClass))
		return *existing;

	UPoolManagerBase* newPool = NewObject<UPoolManagerBase>(this, InManagerClass);
	if (!newPool || !newPool->Init(GetWorld()))
		return nullptr;

	ClientManagerPools.Add(InManagerClass, newPool);
	return newPool;
}


UPoolManagerBase* UPoolSubsystem::EnsureGetServerPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("EnsureGetServerPoolByManagerClass"));
	if (!InManagerClass)
	{
		return nullptr;
	}

	if (UPoolManagerBase** Found = ServerManagerPools.Find(InManagerClass))
		return *Found;

	return RegisterServerPoolByManagerClass(InManagerClass);
}

UPoolManagerBase* UPoolSubsystem::EnsureGetClientPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("EnsureGetClientPoolByManagerClass"));
	if (!InManagerClass)
	{
		return nullptr;
	}

	if (UPoolManagerBase** Found = ClientManagerPools.Find(InManagerClass))
		return *Found;

	return RegisterClientPoolByManagerClass(InManagerClass);
}

UPoolManagerBase* UPoolSubsystem::EnsureGetServerPoolByActorClass(TSubclassOf<AActor> InActorClass)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("EnsureGetServerPoolByActorClass"));
	LogVerbose(FString::Printf(TEXT("EnsureGetServerPoolByActorClass")));
	if (!InActorClass || !GetWorld()) return nullptr;
	
	if (UPoolManagerBase** runtime = ServerRuntimePools.Find(InActorClass))
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] EnsureGetServerPoolByActorClass Class=%s -> runtime pool"), *GetNameSafe(InActorClass));
		return *runtime;
	}
	
	if (UPoolManagerBase* existing = FindPoolByActorClassInMap(ServerManagerPools, InActorClass))
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] EnsureGetServerPoolByActorClass Class=%s -> manager pool"), *GetNameSafe(InActorClass));
		return existing;
	}
	
	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] EnsureGetServerPoolByActorClass Class=%s NOT found"), *GetNameSafe(InActorClass));
	LogNoPoolSuggestion(FString::Printf(TEXT("server pool NOT found for %s"), *GetNameSafe(InActorClass)));
	return nullptr;
}

UPoolManagerBase* UPoolSubsystem::EnsureGetClientPoolByActorClass(TSubclassOf<AActor> InActorClass)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("EnsureGetClientPoolByActorClass"));
	LogVerbose(FString::Printf(TEXT("EnsureGetClientPoolByActorClass")));
	if (!InActorClass || !GetWorld()) return nullptr;
	
	if (UPoolManagerBase** runtime = ClientRuntimePools.Find(InActorClass))
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] EnsureGetClientPoolByActorClass Class=%s -> runtime pool"), *GetNameSafe(InActorClass));
		return *runtime;
	}
	
	if (UPoolManagerBase* existing = FindPoolByActorClassInMap(ClientManagerPools, InActorClass))
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] EnsureGetClientPoolByActorClass Class=%s -> manager pool"), *GetNameSafe(InActorClass));
		return existing;
	}
	
	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] EnsureGetClientPoolByActorClass Class=%s NOT found"), *GetNameSafe(InActorClass));
	LogNoPoolSuggestion(FString::Printf(TEXT("client pool NOT found for %s"), *GetNameSafe(InActorClass)));
	return nullptr;
}

UPoolManagerBase* UPoolSubsystem::EnsureGetServerPoolByActorClassWithCount(TSubclassOf<AActor> InActorClass, int32 Count)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("EnsureGetServerPoolByActorClassWithCount"));
	if (!InActorClass || !GetWorld())
		return nullptr;

	if (UPoolManagerBase** Runtime = ServerRuntimePools.Find(InActorClass))
	{
		if (Count > 0) (*Runtime)->Prewarm(nullptr, Count);
		return *Runtime;
	}
	if (UPoolManagerBase* Existing = FindPoolByActorClassInMap(ServerManagerPools, InActorClass))
	{
		if (Count > 0) Existing->Prewarm(nullptr, Count);
		return Existing;
	}

	// Create server runtime pool (same flow as CreatePoolForActor but server-only)
	UPoolManagerBase* NewPool = NewObject<UPoolManagerBase>(this, UPoolManagerBase::StaticClass());
	if (!NewPool || !NewPool->Init(GetWorld()))
		return nullptr;
	NewPool->SetManagedActorClass(InActorClass);
	NewPool->SetPrewarmCount(Count);
	if (Count > 0)
		NewPool->Prewarm(nullptr, Count);
	ServerRuntimePools.Add(InActorClass, NewPool);
	LogNoPoolSuggestion(FString::Printf(TEXT("EnsureGetServerPoolByActorClassWithCount: created server runtime pool for %s (prewarm=%d)"), *GetNameSafe(InActorClass), Count));
	return NewPool;
}

void UPoolSubsystem::PrewarmServerByManagerClass(TSubclassOf<UPoolManagerBase> ManagerClass, int32 Count)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("PrewarmServerByManagerClass"));
	if (!ManagerClass || Count <= 0)
		return;
	if (UPoolManagerBase* Pool = EnsureGetServerPoolByManagerClass(ManagerClass))
	{
		Pool->Prewarm(nullptr, Count);
	}
}

void UPoolSubsystem::PrewarmClientByManagerClass(TSubclassOf<UPoolManagerBase> ManagerClass, int32 Count)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("PrewarmClientByManagerClass"));
	if (!ManagerClass || Count <= 0)
		return;
	if (UPoolManagerBase* Pool = EnsureGetClientPoolByManagerClass(ManagerClass))
	{
		Pool->Prewarm(nullptr, Count);
	}
}

void UPoolSubsystem::ReturnSelfToPool(AActor* InActor)
{
	FPoolSubsystemLogScope LogScope(this, TEXT("ReturnSelfToPool"));
	if (!IsValid(InActor))
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] ReturnSelfToPool actor invalid"));
		return;
	}

	uint8 Mode = 0;
	const bool bHasMode = GetSpawnedActorReplicationMode(InActor, Mode);
	if (bHasMode && Mode == 2 && !InActor->HasAuthority())
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] ReturnSelfToPool skip Replicated actor on client Actor=%s"), *GetNameSafe(InActor));
		return;
	}

	if (TryReturnToPool(ServerManagerPools, InActor) ||
		TryReturnToPool(ClientManagerPools, InActor) ||
		TryReturnToPool(ServerRuntimePools, InActor) ||
		TryReturnToPool(ClientRuntimePools, InActor))
	{
		UnregisterSpawnedActorReplicationMode(InActor);
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] ReturnSelfToPool returned to pool Actor=%s Mode=%d"), *GetNameSafe(InActor), (int32)Mode);
		return;
	}

	if (InActor->HasAuthority() && !InActor->IsActorBeingDestroyed())
	{
		UnregisterSpawnedActorReplicationMode(InActor);
		InActor->Destroy();
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[PoolSubsystem] ReturnSelfToPool no pool for Actor=%s -> Destroy()"), *GetNameSafe(InActor->GetClass()));
		LogNoPoolSuggestion(FString::Printf(
			TEXT("[ReturnSelf] Pool not found for '%s' -> Destroy()"),
			*GetNameSafe(InActor->GetClass())));
	}
}

void UPoolSubsystem::RegisterSpawnedActorReplicationMode(AActor* Actor, uint8 Mode)
{
	if (!Actor) return;
	SpawnedActorReplicationMode.Add(TWeakObjectPtr<AActor>(Actor), Mode);
}

void UPoolSubsystem::UnregisterSpawnedActorReplicationMode(AActor* Actor)
{
	if (!Actor) return;
	SpawnedActorReplicationMode.Remove(TWeakObjectPtr<AActor>(Actor));
}

bool UPoolSubsystem::GetSpawnedActorReplicationMode(AActor* Actor, uint8& OutMode) const
{
	if (!Actor) return false;
	if (const uint8* Ptr = SpawnedActorReplicationMode.Find(TWeakObjectPtr<AActor>(Actor)))
	{
		OutMode = *Ptr;
		return true;
	}
	return false;
}

void UPoolSubsystem::BroadcastServerSpawnPooledRequested(UWorld* World, TSubclassOf<AActor> ActorClass, const FTransform& Transform, AActor* Owner, bool bAutoActivate)
{
	OnServerSpawnPooledRequested.Broadcast(World, ActorClass, Transform, Owner, bAutoActivate);
}

void UPoolSubsystem::HandleServerSpawnPooledRequested(UWorld* World, TSubclassOf<AActor> ActorClass, const FTransform& Transform, AActor* Owner, bool bAutoActivate)
{
	if (!World || !*ActorClass)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolSubsystem] HandleServerSpawnPooledRequested skipped: World or ActorClass invalid"));
		return;
	}
	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolSubsystem] HandleServerSpawnPooledRequested Class=%s Owner=%s World=%s"), *GetNameSafe(ActorClass), *GetNameSafe(Owner), *GetNameSafe(World));
	UPoolManagerBase* Pool = EnsureGetServerPoolByActorClass(ActorClass);
	if (!Pool) Pool = CreatePoolForActor(ActorClass, 0);
	if (!Pool)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolSubsystem] HandleServerSpawnPooledRequested no pool for %s"), *GetNameSafe(ActorClass));
		return;
	}
	AActor* Actor = Pool->AcquireBP(Transform, bAutoActivate);
	if (!Actor)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolSubsystem] HandleServerSpawnPooledRequested AcquireBP failed Class=%s"), *GetNameSafe(ActorClass));
		return;
	}
	if (Owner) Actor->SetOwner(Owner);
	RegisterSpawnedActorReplicationMode(Actor, 2); // Replicated
	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolSubsystem] HandleServerSpawnPooledRequested SPAWNED Actor=%s Replicated"), *GetNameSafe(Actor));
}

void UPoolSubsystem::EnsureServerOwnedReplicationBridges()
{
	UWorld* World = GetWorld();
	const TCHAR* Role = BridgeLogRole(World);
	if (!World || World->GetNetMode() == NM_Client)
	{
		return;
	}

	TArray<TWeakObjectPtr<APlayerController>> KeysToRemove;
	for (const TPair<TWeakObjectPtr<APlayerController>, TWeakObjectPtr<APoolReplicationBridge>>& Pair : OwnedReplicationBridges)
	{
		if (!Pair.Key.IsValid() || !Pair.Value.IsValid())
		{
			KeysToRemove.Add(Pair.Key);
		}
	}
	for (const TWeakObjectPtr<APlayerController>& Key : KeysToRemove)
	{
		OwnedReplicationBridges.Remove(Key);
	}

	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* PC = It->Get();
		if (!IsValid(PC))
		{
			continue;
		}

		if (TWeakObjectPtr<APoolReplicationBridge>* ExistingBridgePtr = OwnedReplicationBridges.Find(PC))
		{
			if (ExistingBridgePtr->IsValid())
			{
				continue;
			}
		}

		FActorSpawnParameters SpawnParams;
		SpawnParams.Owner = PC;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		APoolReplicationBridge* Bridge = World->SpawnActor<APoolReplicationBridge>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		if (Bridge)
		{
			OwnedReplicationBridges.Add(PC, Bridge);
			if (!ReplicationBridge.IsValid())
			{
				ReplicationBridge = Bridge;
			}
			if (IsGlobalDebugEnabled(DebugKey, true))
			{
				UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] EnsureServerOwnedReplicationBridges SPAWNED bridge=%s ownerPC=%s"),
					Role, *GetNameSafe(Bridge), *GetNameSafe(PC));
			}
		}
		else if (IsGlobalDebugEnabled(DebugKey, true))
		{
			UE_LOG(PoolSubsystemsLog, Warning, TEXT("%s [PoolSubsystem] EnsureServerOwnedReplicationBridges FAILED for ownerPC=%s"), Role, *GetNameSafe(PC));
		}
	}
}

APoolReplicationBridge* UPoolSubsystem::SpawnReplicationBridgeForDebug()
{
	UWorld* World = GetWorld();
	const TCHAR* Role = BridgeLogRole(World);
	if (!World)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
		{
			UE_LOG(PoolSubsystemsLog, Warning, TEXT("%s [PoolSubsystem] SpawnReplicationBridgeForDebug failed: World is null"), Role);
		}
		return nullptr;
	}

	const bool bServer = (World->GetNetMode() == NM_DedicatedServer || World->GetAuthGameMode() != nullptr);
	if (IsGlobalDebugEnabled(DebugKey, true))
	{
		UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] SpawnReplicationBridgeForDebug called World=%s NetMode=%d bServer=%d"),
			Role, *GetNameSafe(World), (int32)World->GetNetMode(), bServer ? 1 : 0);
	}

	if (!bServer)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
		{
			UE_LOG(PoolSubsystemsLog, Warning, TEXT("%s [PoolSubsystem] SpawnReplicationBridgeForDebug ignored: must be called on SERVER"), Role);
		}
		return nullptr;
	}

	APoolReplicationBridge* Bridge = GetOrCreateReplicationBridge();
	if (IsGlobalDebugEnabled(DebugKey, true))
	{
		UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] SpawnReplicationBridgeForDebug result=%s"), Role, Bridge ? *GetNameSafe(Bridge) : TEXT("null"));
	}
	return Bridge;
}

APoolReplicationBridge* UPoolSubsystem::GetOrCreateReplicationBridge()
{
	UWorld* World = GetWorld();
	const TCHAR* Role = BridgeLogRole(World);
	if (!IsValid(World) || !World->IsGameWorld() || !World->PersistentLevel)
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge invalid world or no PersistentLevel"), Role);
		return nullptr;
	}

	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge enter World=%s NetMode=%d PersistentLevel=%s"),
			Role, *GetNameSafe(World), (int32)World->GetNetMode(), World->PersistentLevel ? *World->PersistentLevel->GetName() : TEXT("null"));

	if (APoolReplicationBridge* Bridge = ReplicationBridge.Get())
	{
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge return cached %s"), Role, *GetNameSafe(Bridge));
		return Bridge;
	}

	if (World->GetNetMode() == NM_Client)
	{
		APlayerController* LocalPC = World->GetFirstPlayerController();
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge CLIENT path: iterating world for bridges LocalPC=%s"), Role, *GetNameSafe(LocalPC));

		int32 BridgeCount = 0;
		for (TActorIterator<APoolReplicationBridge> It(World); It; ++It)
		{
			APoolReplicationBridge* Candidate = *It;
			BridgeCount++;
			if (Candidate && Candidate->GetOwner() == LocalPC)
			{
				ReplicationBridge = Candidate;
				if (IsGlobalDebugEnabled(DebugKey, true))
					UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge client FOUND OWNED bridge %s owner=%s (bridgeCountInWorld=%d)"),
						Role, *GetNameSafe(Candidate), *GetNameSafe(Candidate->GetOwner()), BridgeCount);
				return Candidate;
			}
		}

		for (TActorIterator<APoolReplicationBridge> It(World); It; ++It)
		{
			APoolReplicationBridge* Candidate = *It;
			if (Candidate)
			{
				ReplicationBridge = Candidate;
				if (IsGlobalDebugEnabled(DebugKey, true))
					UE_LOG(PoolSubsystemsLog, Warning, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge client fallback bridge=%s owner=%s (not owned by LocalPC=%s)"),
						Role, *GetNameSafe(Candidate), *GetNameSafe(Candidate->GetOwner()), *GetNameSafe(LocalPC));
				return Candidate;
			}
		}

		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge client NO bridge in world (bridgeCountInWorld=%d)"), Role, BridgeCount);
		return nullptr;
	}

	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge SERVER path: ensure owned bridges"), Role);

	EnsureServerOwnedReplicationBridges();
	for (const TPair<TWeakObjectPtr<APlayerController>, TWeakObjectPtr<APoolReplicationBridge>>& Pair : OwnedReplicationBridges)
	{
		if (Pair.Value.IsValid())
		{
			ReplicationBridge = Pair.Value.Get();
			if (IsGlobalDebugEnabled(DebugKey, true))
				UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge server using owned bridge %s ownerPC=%s"),
					Role, *GetNameSafe(ReplicationBridge.Get()), *GetNameSafe(Pair.Key.Get()));
			return ReplicationBridge.Get();
		}
	}

	if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Warning, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge server has no owned PC bridges, spawning fallback unowned bridge"), Role);

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	APoolReplicationBridge* Bridge = World->SpawnActor<APoolReplicationBridge>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
	if (Bridge)
	{
		ReplicationBridge = Bridge;
		if (IsGlobalDebugEnabled(DebugKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge server SPAWNED fallback bridge %s bReplicates=%d level=%s"),
				Role, *GetNameSafe(Bridge), Bridge->GetIsReplicated() ? 1 : 0, Bridge->GetLevel() ? *Bridge->GetLevel()->GetName() : TEXT("null"));
	}
	else if (IsGlobalDebugEnabled(DebugKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("%s [PoolSubsystem] GetOrCreateReplicationBridge server SpawnActor FAILED"), Role);
	return Bridge;
}

