#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "PoolReplicationBridge.generated.h"

/**
 * Служебный актор: при SpawnPooledActorWithReplication(Replicated) с клиента
 * библиотека вызывает Server RPC; сервер выполняет спавн через делегат подсистемы.
 */
UCLASS(NotBlueprintable, Transient)
class OBJECTPOOLSUBSYSTEM_API APoolReplicationBridge : public AActor
{
	GENERATED_BODY()

public:
	APoolReplicationBridge();

	UFUNCTION(Server, Reliable)
	void ServerSpawnPooledActorWithReplication(TSubclassOf<AActor> ActorClass, FTransform Transform, AActor* PoolOwner, bool bAutoActivate);

protected:
	virtual void BeginPlay() override;
};
