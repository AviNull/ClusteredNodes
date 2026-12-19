#pragma once

#include "CoreMinimal.h"
#include "ClusteredNodesPlanner.h"
#include "FGSaveInterface.h"
#include "Subsystem/ModSubsystem.h"
#include "UObject/SoftObjectPath.h"
#include "Resources/FGResourceNode.h"
#include "ClusteredNodesSubsystem.generated.h"

UCLASS()
class CLUSTEREDNODES_API AClusteredNodesSubsystem : public AModSubsystem, public IFGSaveInterface
{
	GENERATED_BODY()

public:
	AClusteredNodesSubsystem();

	/** Executes the early-game reroll after checking authority, authorization, and world safety. */
	bool ExecuteManualReroll(
		class AFGPlayerController* RequestingPlayer,
		const FString& RequesterName,
		FString& OutResult,
		bool bIsPlayerSender = true,
		TOptional<int32> RequestedSeed = TOptional<int32>());

	/** Builds a human-readable summary of the active seed, status, and live node counts. */
	FString BuildWorldStatusSummary() const;

	int32 GetActiveSeed() const { return RandomizationSeed; }

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	// Begin IFGSaveInterface
	virtual void PreSaveGame_Implementation(int32 SaveVersion, int32 GameVersion) override {}
	virtual void PostSaveGame_Implementation(int32 SaveVersion, int32 GameVersion) override {}
	virtual void PreLoadGame_Implementation(int32 SaveVersion, int32 GameVersion) override {}
	virtual void PostLoadGame_Implementation(int32 SaveVersion, int32 GameVersion) override;
	virtual void GatherDependencies_Implementation(TArray<UObject*>& OutDependentObjects) override {}
	virtual bool NeedTransform_Implementation() override { return false; }
	virtual bool ShouldSave_Implementation() const override { return true; }
	// End IFGSaveInterface

private:
	void InitializeSeedState();
	void CollectResourceNodes();
	void BuildPlannedLayout(int32 PlanningSeed);
	bool ApplyPlannedLayout(FString* OutLinkedDepositSummary = nullptr, bool bUpdateLinkedDeposits = true);
	bool RebuildRandomizedNodeIdentitySet();
	int32 DestroyLoadedLinkedDeposits(class ULevel* Level, int32& OutLoadedLinkedDepositCount);
	void SyncLoadedLinkedDeposits(class ULevel* Level, int32& OutLoadedLinkedDepositCount, int32& OutUpdatedCount, int32& OutDestroyedCount);
	bool SyncSolidLinkedDeposit(class AFGResourceDeposit* Deposit, TSubclassOf<class UFGResourceDescriptor> DesiredResource) const;
	void ActivateLinkedDepositManagement();
	void RegisterLinkedDepositHandler();
	void UnregisterLinkedDepositHandler();
	void HandleLevelAddedToWorld(class ULevel* InLevel, class UWorld* InWorld);
	void QueueLinkedDepositsFromStreamingLevel(class ULevel* Level);
	void QueueAllLoadedLinkedDeposits();
	void ProcessDeferredLinkedDeposits();
	void ClearDeferredLinkedDeposits();
	void InvalidateResourceScannerCaches() const;
	bool IsRerollRequesterAuthorized(class AFGPlayerController* RequestingPlayer, bool bIsPlayerSender) const;
	bool HasRerollSafetyBlockers(int32& OutOccupiedNodeCount, int32& OutRadarTowerCount) const;
	FString BuildPlannedResourceSummary() const;
	void ReleasePlanningBuffers();
	void RegisterChatCommands();
	static bool IsClusteredResource(FName ResourceClass);
	static bool CanDepositUseResource(TSubclassOf<class UFGResourceDescriptor> ResourceClass);

	UPROPERTY(SaveGame)
	int32 RandomizationSeed = 0;

	UPROPERTY(SaveGame)
	bool bClusteredNodesInitialized = false;

	/** Set when initial generation was intentionally skipped (existing factories or incompatible world preset). */
	UPROPERTY(SaveGame)
	bool bAutoGenerationSkipped = false;

	/** Set only after a reroll has fully applied and verified; linked finite deposits are then removed natively. */
	UPROPERTY(SaveGame)
	bool bLinkedDepositsRemovedByReroll = false;

	/** Effective non-clustered dispersion radius (cm) achieved by the most recent planned layout. */
	UPROPERTY(SaveGame)
	float EffectiveNonClusteredDispersionRadius = 0.0f;

	bool bSeedStateHandled = false;
	bool bGenerateLayoutOnBeginPlay = false;
	bool bRerollInProgress = false;
	bool bInitialLinkedDepositSweepCompleted = false;
	TOptional<double> LastRerollAttemptTime;
	FDelegateHandle LinkedDepositLevelAddedHandle;
	TSet<FSoftObjectPath> RandomizedNodeSoftPaths;
	TSet<TWeakObjectPtr<class AFGResourceDeposit>> PendingLinkedDeposits;
	FTimerHandle DeferredLinkedDepositTimerHandle;
	bool bDeferredLinkedDepositProcessingScheduled = false;

	UPROPERTY()
	TArray<FClusteredNodeData> ClusteredNodes;

	UPROPERTY()
	TArray<FClusteredNodeData> NonClusteredNodes;

	UPROPERTY()
	TArray<FClusteredNodePlannedAssignment> PlannedLayout;
};
