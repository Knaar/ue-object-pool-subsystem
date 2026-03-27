#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "PoolSubsystem.generated.h"

class UPoolManagerBase;
class APoolReplicationBridge;
class APlayerController;

/** Вызывается на сервере при получении RPC от клиента для Replicated-спавна. Игра подписывается и вызывает спавн. */
DECLARE_MULTICAST_DELEGATE_FiveParams(FOnServerSpawnPooledRequested, UWorld*, TSubclassOf<AActor>, const FTransform&, AActor*, bool);

DECLARE_LOG_CATEGORY_EXTERN(PoolSubsystemsLog, Log, All);

/* ============================================================
 *   Class: UPoolSubsystem
 *   Purpose: World subsystem to manage server/client object pools
 * ============================================================ */

// ============================================================
// Main class
// ============================================================

UCLASS()
class OBJECTPOOLSUBSYSTEM_API UPoolSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

/* ============================================================
 *   Constructors / Lifecycle
 * ============================================================ */
public:
	UPoolSubsystem();
	~UPoolSubsystem();

	virtual void Initialize(FSubsystemCollectionBase& InCollection) override;
	virtual void Deinitialize() override;

/* ============================================================
 *   Properties
 * ============================================================ */
protected:
	/** Pools registered by manager class (Server). */
	UPROPERTY(Transient)
	TMap<TSubclassOf<UPoolManagerBase>, UPoolManagerBase*> ServerManagerPools;

	/** Pools registered by manager class (Client). */
	UPROPERTY(Transient)
	TMap<TSubclassOf<UPoolManagerBase>, UPoolManagerBase*> ClientManagerPools;

	/** Runtime pools keyed by actor class (Server). */
	UPROPERTY(Transient)
	TMap<TSubclassOf<AActor>, UPoolManagerBase*> ServerRuntimePools;

	/** Runtime pools keyed by actor class (Client). */
	UPROPERTY(Transient)
	TMap<TSubclassOf<AActor>, UPoolManagerBase*> ClientRuntimePools;

	/** Режим репликации акторов, заспавненных через SpawnPooledActorWithReplication (uint8 = ESpawnPooledReplication). */
	TMap<TWeakObjectPtr<AActor>, uint8> SpawnedActorReplicationMode;

	/** Мост для RPC Replicated-спавна с клиента. На сервере создаётся при первом запросе. */
	TWeakObjectPtr<APoolReplicationBridge> ReplicationBridge;

	/** Серверные мосты, привязанные к owner-контроллеру (для корректного Server RPC ownership). */
	TMap<TWeakObjectPtr<APlayerController>, TWeakObjectPtr<APoolReplicationBridge>> OwnedReplicationBridges;

	/** Таймер поддержания owner-мостов на сервере для подключившихся клиентов. */
	FTimerHandle EnsureOwnedBridgesTimerHandle;

public:
	/** Optional handle for world init binding. */
	FDelegateHandle PostWorldInitHandle;

	/** Global debug key for settings lookup. */
	UPROPERTY(EditAnywhere, Category="Pool|Debug")
	FName DebugKey = "PoolSubsystemsLog";

	/** Global verbose debug key for entry/exit logs. */
	UPROPERTY(EditAnywhere, Category="Pool|Debug")
	FName VerboseDebugKey = "PoolSubsystemsVerboseLog";

/* ============================================================
 *   Methods
 * ============================================================ */
public:
	// -------- Register --------
	/**
	 * @brief Create a SERVER pool for the manager class. If it exists, return it.
	 * @param InManagerClass Pool manager class.
	 * @return Pool manager or nullptr.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Register")
	virtual UPoolManagerBase* RegisterServerPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass);

	/**
	 * @brief Create a CLIENT pool for the manager class. If it exists, return it.
	 * @param InManagerClass Pool manager class.
	 * @return Pool manager or nullptr.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Register")
	virtual UPoolManagerBase* RegisterClientPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass);

	// -------- Prewarm --------
	/**
	 * @brief Prewarm one SERVER pool for the class.
	 * @param InManagerClass Manager class.
	 * @param InCount How many to pre-spawn.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Prewarm")
	virtual void PrewarmServerByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass, int32 InCount);

	/**
	 * @brief Prewarm one CLIENT pool for the class.
	 * @param InManagerClass Manager class.
	 * @param InCount How many to pre-spawn.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Prewarm")
	virtual void PrewarmClientByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass, int32 InCount);

	// -------- Runtime --------
	/**
	 * @brief Return this actor back to its pool.
	 * Если актор был заспавнен с Replicated и вызов с клиента — ничего не делаем.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Runtime", meta=(DefaultToSelf="InActor"))
	virtual void ReturnSelfToPool(AActor* InActor);

	/** Зарегистрировать режим репликации для актора (Mode = (uint8)ESpawnPooledReplication). */
	void RegisterSpawnedActorReplicationMode(AActor* Actor, uint8 Mode);
	/** Убрать регистрацию при возврате в пул. */
	void UnregisterSpawnedActorReplicationMode(AActor* Actor);
	/** Получить режим (0=CallerOnly, 1=OwnerOnly, 2=Replicated). Возвращает false, если не зарегистрирован. */
	bool GetSpawnedActorReplicationMode(AActor* Actor, uint8& OutMode) const;

	/** Подпишитесь на этот делегат, чтобы при вызове Replicated-спавна с клиента выполнить спавн на сервере. */
	FOnServerSpawnPooledRequested OnServerSpawnPooledRequested;

	/** Вызвать делегат (внутренний вызов из bridge RPC). */
	void BroadcastServerSpawnPooledRequested(UWorld* World, TSubclassOf<AActor> ActorClass, const FTransform& Transform, AActor* Owner, bool bAutoActivate);

	/** Мост для RPC: на сервере создаётся при первом запросе, реплицируется клиентам. */
	APoolReplicationBridge* GetOrCreateReplicationBridge();

	/** Принудительно создать/получить ReplicationBridge (для отладки из Blueprint, вызывать на сервере). */
	UFUNCTION(BlueprintCallable, Category="Pool|Replication")
	APoolReplicationBridge* SpawnReplicationBridgeForDebug();

	/** @brief Destroy and clear all pools & actors (server+client, runtime+registered). */
	UFUNCTION(BlueprintCallable, Category="Pool|Maintenance")
	virtual void ClearAllPools();

	/**
	 * @brief Create a runtime pool for an actor class (only if none exists anywhere).
	 * @param InActorClass Actor class to manage.
	 * @param InPrewarmCount How many to pre-spawn.
	 * @return Pool manager or nullptr.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Runtime")
	virtual UPoolManagerBase* CreatePoolForActor(TSubclassOf<AActor> InActorClass, int32 InPrewarmCount);

	// -------- Getters --------
	/**
	 * @brief Get SERVER pool for T manager class.
	 * @tparam T Manager type.
	 * @return Pool manager or nullptr.
	 */
	template <typename T>
	UPoolManagerBase* GetServerManagerPool() const
	{
		struct FScopeLog
		{
			const UPoolSubsystem* Self = nullptr;
			const TCHAR* Name = nullptr;
			FScopeLog(const UPoolSubsystem* InSelf, const TCHAR* InName)
				: Self(InSelf), Name(InName)
			{
				if (Self && Name)
				{
					const_cast<UPoolSubsystem*>(Self)->LogVerbose(
						FString::Printf(TEXT("%s enter"), Name));
				}
			}
			~FScopeLog()
			{
				if (Self && Name)
				{
					const_cast<UPoolSubsystem*>(Self)->LogVerbose(
						FString::Printf(TEXT("%s exit"), Name));
				}
			}
		} LogScope(this, TEXT("GetServerManagerPool"));

		const TSubclassOf<UPoolManagerBase> key = T::StaticClass();
		if (UPoolManagerBase* const* found = ServerManagerPools.Find(key))
		{
			return *found;
		}
		return nullptr;
	}

	/**
	 * @brief Get CLIENT pool for T manager class.
	 * @tparam T Manager type.
	 * @return Pool manager or nullptr.
	 */
	template <typename T>
	UPoolManagerBase* GetClientManagerPool() const
	{
		struct FScopeLog
		{
			const UPoolSubsystem* Self = nullptr;
			const TCHAR* Name = nullptr;
			FScopeLog(const UPoolSubsystem* InSelf, const TCHAR* InName)
				: Self(InSelf), Name(InName)
			{
				if (Self && Name)
				{
					const_cast<UPoolSubsystem*>(Self)->LogNoPoolSuggestion(
						FString::Printf(TEXT("%s enter"), Name));
				}
			}
			~FScopeLog()
			{
				if (Self && Name)
				{
					const_cast<UPoolSubsystem*>(Self)->LogNoPoolSuggestion(
						FString::Printf(TEXT("%s exit"), Name));
				}
			}
		} LogScope(this, TEXT("GetClientManagerPool"));

		const TSubclassOf<UPoolManagerBase> key = T::StaticClass();
		if (UPoolManagerBase* const* found = ClientManagerPools.Find(key))
		{
			return *found;
		}
		return nullptr;
	}

	/**
	 * @brief Ensure SERVER pool exists for manager class (create if missing).
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Get")
	virtual UPoolManagerBase* EnsureGetServerPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass);

	/**
	 * @brief Ensure CLIENT pool exists for manager class (create if missing).
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Get")
	virtual UPoolManagerBase* EnsureGetClientPoolByManagerClass(TSubclassOf<UPoolManagerBase> InManagerClass);

	/**
	 * @brief Ensure SERVER pool exists for actor class.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Get")
	virtual UPoolManagerBase* EnsureGetServerPoolByActorClass(TSubclassOf<AActor> InActorClass);

	/**
	 * @brief Ensure CLIENT pool exists for actor class.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Get")
	virtual UPoolManagerBase* EnsureGetClientPoolByActorClass(TSubclassOf<AActor> InActorClass);

	/**
	 * @brief Ensure SERVER pool exists for actor class with prewarm count.
	 */
	UFUNCTION(BlueprintCallable, Category="Pool|Get")
	virtual UPoolManagerBase* EnsureGetServerPoolByActorClassWithCount(TSubclassOf<AActor> InActorClass, int32 InCount);

protected:
	// -------- Helpers --------
	/** @brief Generic map cleanup (manager-class keyed). */
	virtual void DeleteMap(TMap<TSubclassOf<UPoolManagerBase>, UPoolManagerBase*>& InMap);

	/** @brief Generic map cleanup (actor-class keyed). */
	virtual void DeleteMap(TMap<TSubclassOf<AActor>, UPoolManagerBase*>& InMap);

public:
	// -------- Debug --------
	/** @brief Logging helper gated by global debug settings. */
	virtual void LogNoPoolSuggestion(const FString& InText);

	/** @brief Verbose logging helper gated by global debug settings. */
	virtual void LogVerbose(const FString& InText);

private:
	/** Сервер: гарантирует наличие bridge с owner для каждого PlayerController. */
	void EnsureServerOwnedReplicationBridges();

	/** Обработчик RPC: Replicated-спавн на сервере (плагин самодостаточен). */
	void HandleServerSpawnPooledRequested(UWorld* World, TSubclassOf<AActor> ActorClass, const FTransform& Transform, AActor* Owner, bool bAutoActivate);
};
