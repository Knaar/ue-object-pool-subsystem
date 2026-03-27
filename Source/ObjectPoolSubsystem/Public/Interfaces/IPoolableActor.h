#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "IPoolableActor.generated.h"

// Example: \Engine\Source\Editor\AnimGraph\Public\IClassVariableCreator.h

/**
 * @brief Interface class for pooled actors (U part).
 * @note Use it to handle pool activate/deactivate events.
 */
UINTERFACE(BlueprintType)
class OBJECTPOOLSUBSYSTEM_API UIPoolableActor : public UInterface
{
	GENERATED_BODY()
};


/**
 * @brief Interface for actors that live in a pool.
 * @note Implement these events in your actor.
 */
class OBJECTPOOLSUBSYSTEM_API IIPoolableActor
{
	GENERATED_BODY()

public:
	#pragma region Functions | Notify

	/**
	 * @brief Called when actor is taken from pool.
	 * @param InTransform Where and how to place actor.
	 * @param bAutoActivate Should actor start active logic.
	 */
	UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="Notify")
	void OnPooledActivated(const FTransform& InTransform, bool bAutoActivate);

	/**
	 * @brief Called when actor is going back to pool (before store).
	 */
	UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="Notify")
	void OnPooledDeactivated();

	/**
	 * @brief Called after actor is stored in pool.
	 */
	UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="Notify")
	void OnReturnedToPool();

	/**
	 * @brief Ask pool to take this actor back.
	 */
	
	#pragma endregion Functions | Notify

};