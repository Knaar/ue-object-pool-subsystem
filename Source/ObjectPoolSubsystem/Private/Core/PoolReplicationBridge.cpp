#include "Core/PoolReplicationBridge.h"
#include "Core/PoolSubsystem.h"
#include "Core/PoolGlobalDebug.h"
#include "Engine/World.h"

static const FName PoolSubsystemsLogKey(TEXT("PoolSubsystemsLog"));

APoolReplicationBridge::APoolReplicationBridge()
{
	bReplicates = true;
	bAlwaysRelevant = true;
	SetReplicateMovement(false);
}

void APoolReplicationBridge::BeginPlay()
{
	Super::BeginPlay();
}

void APoolReplicationBridge::ServerSpawnPooledActorWithReplication_Implementation(TSubclassOf<AActor> ActorClass, FTransform Transform, AActor* PoolOwner, bool bAutoActivate)
{
	UWorld* World = GetWorld();
	if (!World || !*ActorClass)
	{
		if (IsGlobalDebugEnabled(PoolSubsystemsLogKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolReplicationBridge] ServerSpawnPooled RPC IGNORED: World or Class invalid"));
		return;
	}
	if (IsGlobalDebugEnabled(PoolSubsystemsLogKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolReplicationBridge] ServerSpawnPooled RPC received Class=%s Owner=%s World=%s Bridge=%s"),
			*GetNameSafe(ActorClass), *GetNameSafe(PoolOwner), *GetNameSafe(World), *GetName());
	UPoolSubsystem* Subsystem = World->GetSubsystem<UPoolSubsystem>();
	if (Subsystem)
	{
		Subsystem->BroadcastServerSpawnPooledRequested(World, ActorClass, Transform, PoolOwner, bAutoActivate);
		if (IsGlobalDebugEnabled(PoolSubsystemsLogKey, true))
			UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolReplicationBridge] ServerSpawnPooled RPC -> BroadcastServerSpawnPooledRequested ok"));
	}
	else if (IsGlobalDebugEnabled(PoolSubsystemsLogKey, true))
		UE_LOG(PoolSubsystemsLog, Log, TEXT("[SERVER] [PoolReplicationBridge] ServerSpawnPooled RPC FAILED: no PoolSubsystem"));
}
