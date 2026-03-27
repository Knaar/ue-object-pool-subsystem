#pragma once

#include "CoreMinimal.h"
#include "PoolReplicationMode.generated.h"

/**
 * Режим репликации при спавне из пула (для SpawnPooledActorWithReplication).
 * Определяет, где существует актор и как работает возврат в пул.
 */
UENUM(BlueprintType)
enum class ESpawnPooledReplication : uint8
{
	/** Спавн только у вызывающего. Return — в пул у того же контекста, без сетевой логики. */
	CallerOnly,

	/** Спавн только у владельца (Owner). Return с овнера — сразу в пул у овнера. */
	OwnerOnly,

	/** Спавн на сервере и репликация всем. Return только на сервере. */
	Replicated
};
