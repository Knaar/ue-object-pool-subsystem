#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "Interfaces/IPoolableActor.h"
#include "PoolManagerBase.generated.h"

class AActor;

DECLARE_LOG_CATEGORY_EXTERN(PoolManagerLog, Log, All);

/* ============================================================
 *   Class: UPoolManagerBase
 *   Purpose: Pool for one actor class. Spawn / keep / reuse.
 * ============================================================ */
 
// ============================================================
// Global types (only for UPoolManagerBase)
// ============================================================

// Delegate
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnPoolActorReleased, AActor*, InActor);

// ============================================================
// Main class
// ============================================================

UCLASS(Blueprintable, meta=(ShowWorldContextPin))
class OBJECTPOOLSUBSYSTEM_API UPoolManagerBase : public UObject
{
	GENERATED_BODY()

/* ============================================================
 *   Local types & delegates
 * ============================================================ */
public:
	// none

/* ============================================================
 *   Ctors / Lifecycle
 * ============================================================ */
public:
	/**
	 * @brief Make object.
	 * @param ObjectInitializer Init data.
	 */
	UPoolManagerBase(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	/**
	 * @brief Init with world.
	 * @param InWorld World.
	 * @return true if ok.
	 */
	virtual bool Init(UWorld* InWorld);

protected:
	/**
	 * @brief Get world.
	 * @return World or nullptr.
	 */
	virtual UWorld* GetWorld() const override;

/* ============================================================
 *   Properties
 * ============================================================ */
protected:
	/** @brief Ready to use. */
	UPROPERTY(Transient, VisibleInstanceOnly, BlueprintReadOnly, Category="Base parameters")
	TArray<TScriptInterface<IIPoolableActor>> InactiveInterfaces;

	/** @brief In game. */
	UPROPERTY(Transient, VisibleInstanceOnly, BlueprintReadOnly, Category="Base parameters")
	TArray<TScriptInterface<IIPoolableActor>> ActiveInterfaces;

	/** @brief Cached world. */
	TWeakObjectPtr<UWorld> WorldPtr;

	/** @brief Left to spawn. */
	int32 PrewarmRemaining = 0;

	/** @brief Spawn per tick. */
	int32 PrewarmBatchSize = 100;

	/** @brief Prewarm timer. */
	FTimerHandle PrewarmTimer;

	/** @brief Default prewarm. */
	UPROPERTY(EditAnywhere, meta=(ClampMin="0"))
	int32 PrewarmCount{10};

	/** @brief Max inactive actors in pool (0 = unlimited). Excess are destroyed on return. */
	UPROPERTY(EditAnywhere, Category="Pool|Limits", meta=(ClampMin="0"))
	int32 MaxPoolSize{0};

	/** @brief Managed class. */
	UPROPERTY(EditAnywhere)
	TSubclassOf<AActor> ActorClass;

	/** @brief All spawned. */
	TArray<AActor*> ActorsInPool;

public:
	/** @brief Auto decay on/off. */
	UPROPERTY(EditAnywhere, Category="Pool|Decay")
	bool bAutoDecay = true;

	/** @brief Decay delay (sec). */
	UPROPERTY(EditAnywhere, Category="Pool|Decay", meta=(ClampMin="0.0"))
	float DecayDelay = 20.f;

	/** @brief Decay timer. */
	FTimerHandle DecayTimer;

	/** @brief Global debug key for settings lookup. */
	UPROPERTY(EditAnywhere, Category="Pool|Debug")
	FName DebugKey = "PoolManagerLog";

	/** @brief Global verbose debug key for entry/exit logs. */
	UPROPERTY(EditAnywhere, Category="Pool|Debug")
	FName VerboseDebugKey = "PoolManagerVerboseLog";

/* ============================================================
 *   Methods
 * ============================================================ */
public:
	// -------- Acquire / Release --------

	/**
	 * @brief Get actor (BP).
	 * @param InTransform Transform.
	 * @param bAutoActivate Auto logic.
	 * @return Actor or nullptr.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool API")
	virtual AActor* AcquireBP(const FTransform& InTransform, bool bAutoActivate = true);

	/**
	 * @brief Get typed actor.
	 * @tparam T Actor type.
	 * @param InTransform Transform.
	 * @param bAutoActivate Auto logic.
	 * @return T or nullptr.
	 */
	template <typename T>
	T* Acquire(const FTransform& InTransform, bool bAutoActivate = true)
	{
		struct FScopeLog
		{
			UPoolManagerBase* Self = nullptr;
			const TCHAR* Name = nullptr;
			FScopeLog(UPoolManagerBase* InSelf, const TCHAR* InName)
				: Self(InSelf), Name(InName)
			{
				if (Self && Name)
				{
					Self->LogVerbose(FString::Printf(TEXT("%s enter"), Name));
				}
			}
			~FScopeLog()
			{
				if (Self && Name)
				{
					Self->LogVerbose(FString::Printf(TEXT("%s exit"), Name));
				}
			}
		} LogScope(this, TEXT("Acquire<T>"));

		if (!GetWorld()) return nullptr;

		TScriptInterface<IIPoolableActor> entry;
		AActor* instance = nullptr;

		if (InactiveUpdate_Pop(entry))
		{
			instance = Cast<AActor>(entry.GetObject());
		}

		if (!instance)
		{
			instance = MakeActor();
			if (!instance) return nullptr;
			entry.SetObject(instance);
			if (instance->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
			{
				entry.SetInterface(static_cast<IIPoolableActor*>(
					instance->GetInterfaceAddress(UIPoolableActor::StaticClass())));
			}
			else
			{
				entry.SetInterface(nullptr);
			}
		}

		if (T* typed = Cast<T>(instance))
		{
			ActiveInterfaces.Add(entry);
			ActivateActor(instance, InTransform, bAutoActivate);
			return typed;
		}

		// type mismatch → back to inactive via updater (arms decay)
		DeactivateActor(instance);
		InactiveUpdate_Add(entry);
		OnActorReleasedDelegate.Broadcast(instance);
		return nullptr;
	}

	/**
	 * @brief Get by class.
	 * @param InActorClass Class.
	 * @param InTransform Transform.
	 * @param bAutoActivate Auto logic.
	 * @param SpawnOnlyFromPool Only from pool.
	 * @param OutError Error text.
	 * @return Actor or nullptr.
	 */
	AActor* Acquire(TSubclassOf<AActor> InActorClass, const FTransform& InTransform, bool bAutoActivate, bool SpawnOnlyFromPool, FString& OutError);

	/**
	 * @brief Release typed.
	 * @tparam T Actor type.
	 * @param InInstance Instance.
	 */
	template <typename T>
	void Release(T* InInstance)
	{
		struct FScopeLog
		{
			UPoolManagerBase* Self = nullptr;
			const TCHAR* Name = nullptr;
			FScopeLog(UPoolManagerBase* InSelf, const TCHAR* InName)
				: Self(InSelf), Name(InName)
			{
				if (Self && Name)
				{
					Self->LogVerbose(FString::Printf(TEXT("%s enter"), Name));
				}
			}
			~FScopeLog()
			{
				if (Self && Name)
				{
					Self->LogVerbose(FString::Printf(TEXT("%s exit"), Name));
				}
			}
		} LogScope(this, TEXT("Release<T>"));

		static_assert(TIsDerivedFrom<T, AActor>::IsDerived, "Release<T> requires T to derive from AActor");
		if (!InInstance) return;

		const int32 idx = ActiveInterfaces.IndexOfByPredicate(
			[InInstance](const TScriptInterface<IIPoolableActor>& e){ return e.GetObject()==InInstance; });
		if (idx == INDEX_NONE)
		{
			return;
		}

		ActiveInterfaces.RemoveAtSwap(idx);
		OnActorReleasedDelegate.Broadcast(InInstance);
		DeactivateActor(InInstance);

		TScriptInterface<IIPoolableActor> entry;
		entry.SetObject(InInstance);
		if (InInstance->GetClass()->ImplementsInterface(UIPoolableActor::StaticClass()))
		{
			entry.SetInterface(static_cast<IIPoolableActor*>(
				InInstance->GetInterfaceAddress(UIPoolableActor::StaticClass())));
			IIPoolableActor::Execute_OnReturnedToPool(InInstance);
		}
		else
		{
			entry.SetInterface(nullptr);
		}
		InactiveUpdate_Add(entry);
	}

	/**
	 * @brief Activate actor.
	 * @param InActor Actor.
	 * @param InTransform Transform.
	 * @param bAutoActivate Auto logic.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool API")
	virtual void ActivateActor(AActor* InActor, const FTransform& InTransform, bool bAutoActivate);

	/**
	 * @brief Deactivate actor.
	 * @param InActor Actor.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool API")
	virtual void DeactivateActor(AActor* InActor);

	/**
	 * @brief Deactivate all.
	 */
	UFUNCTION(BlueprintCallable, Category = "Pool API")
	virtual void DeactivateAllActors();

	/** @brief Add a new actor to the pool without firing callbacks. */
	void PutNewActorIntoPoolSilent(AActor* InActor);
	
	/**
	 * @brief Release (BP).
	 * @param InActorToRelease Actor.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool API")
	virtual void ReleaseBP(AActor* InActorToRelease);

	// -------- Prewarm / Factory --------

	/**
	 * @brief Prewarm store.
	 * @param InActor Unused.
	 * @param InCount Count.
	 */
	virtual void Prewarm(AActor* InActor, int32 InCount);

	/**
	 * @brief Prewarm now.
	 * @param InCount Count.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool API")
	virtual void PrewarmImmediate(int32 InCount);

	/**
	 * @brief Prewarm by timer.
	 * @param InCount Total.
	 * @param InMaxPerTick Max per tick.
	 * @param InInterval Seconds.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool API")
	virtual void PrewarmThrottled(int32 InCount, int32 InMaxPerTick = 100, float InInterval = 0.f);

	/**
	 * @brief Prewarm tick.
	 */
	virtual void PrewarmTick();

	/**
	 * @brief Make actor (ActorClass).
	 * @return New actor or nullptr.
	 */
	UFUNCTION(BlueprintNativeEvent, Category="Pool Factory")
	AActor* MakeActor();

	/**
	 * @brief Make actor of class.
	 * @param InClass Class.
	 * @return New actor or nullptr.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Factory")
	AActor* MakeActorOfClass(TSubclassOf<AActor> InClass);

	// -------- Query / Config / Decay --------

	/**
	 * @brief Clear and destroy.
	 */
	virtual void ClearMemory();

	/**
	 * @brief Owns actor?
	 * @param InActor Actor.
	 * @return true if owned.
	 */
	bool Owns(AActor* InActor) const;

	/**
	 * @brief Get all (copy).
	 * @return Array.
	 */
	UFUNCTION(BlueprintPure, Category = "Pool|Factory")
	TArray<AActor*> GetActorsFromPool() const { return ActorsInPool; }

	/**
	 * @brief Get class.
	 * @return Class.
	 */
	UFUNCTION(BlueprintPure, Category="Pool|Factory")
	TSubclassOf<AActor> GetManagedActorClass() const { return ActorClass; }

	/**
	 * @brief Set class.
	 * @param InClass Class.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Factory")
	void SetManagedActorClass(TSubclassOf<AActor> InClass) { ActorClass = InClass; }

	/**
	 * @brief Set prewarm.
	 * @param inCount Count.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Init")
	void SetPrewarmCount(int32 inCount) { PrewarmCount = FMath::Max(0, inCount); }

	/**
	 * @brief Start decay.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Decay")
	virtual void StartDecayTimer();

	/**
	 * @brief Stop decay.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Decay")
	virtual void StopDecayTimer();

	/**
	 * @brief Decay tick.
	 */
	virtual void OnDecayTimer();

	/**
	 * @brief Pop inactive.
	 * @param OutEntry Entry.
	 * @return true if ok.
	 */
	virtual bool InactiveUpdate_Pop(TScriptInterface<IIPoolableActor>& OutEntry);

	/**
	 * @brief Add inactive.
	 * @param InEntry Entry.
	 */
	virtual void InactiveUpdate_Add(const TScriptInterface<IIPoolableActor>& InEntry);

	/**
	 * @brief Remove last inactive and destroy.
	 * @return true if ok.
	 */
	virtual bool InactiveUpdate_RemoveLast();

/* ============================================================
 *   Event delegates
 * ============================================================ */
public:
	/** @brief On actor released. */
	UPROPERTY(BlueprintAssignable, Category="Events")
	FOnPoolActorReleased OnActorReleasedDelegate;

	/**
	* @brief Get release delegate by ref.
	* @return Delegate ref.
	*/
	FOnPoolActorReleased& OnActorReleased() { return OnActorReleasedDelegate; }

/* ============================================================
 *   Debug
 * ============================================================ */
public:
	/**
	 * @brief Log if enabled.
	 * @param InText Text.
	 */
	virtual void LogNoPoolSuggestion(const FString& InText);

	/**
	 * @brief Verbose log if enabled.
	 * @param InText Text.
	 */
	virtual void LogVerbose(const FString& InText);
};
