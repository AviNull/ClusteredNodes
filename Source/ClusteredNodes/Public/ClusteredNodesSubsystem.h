#pragma once

#include "CoreMinimal.h"
#include "FGSaveInterface.h"
#include "Subsystem/ModSubsystem.h"
#include "UObject/SoftObjectPath.h"
#include "Resources/FGResourceNode.h"
#include "ClusteredNodesSubsystem.generated.h"

USTRUCT()
struct FClusteredNodeData
{
	GENERATED_BODY()

	UPROPERTY()
	FName ResourceClass = NAME_None;

	UPROPERTY()
	FVector Location = FVector::ZeroVector;

	UPROPERTY()
	FRotator Rotation = FRotator::ZeroRotator;

	UPROPERTY()
	TEnumAsByte<EResourcePurity> Purity = EResourcePurity::RP_Normal;

	UPROPERTY()
	TEnumAsByte<EResourceAmount> Amount = EResourceAmount::RA_Infinite;

	UPROPERTY()
	EResourceForm ResourceForm = EResourceForm::RF_INVALID;
};

USTRUCT()
struct FClusteredNodePlannedAssignment
{
	GENERATED_BODY()

	UPROPERTY()
	FName ResourceClass = NAME_None;

	UPROPERTY()
	FVector DestinationLocation = FVector::ZeroVector;

	UPROPERTY()
	FRotator DestinationRotation = FRotator::ZeroRotator;

	UPROPERTY()
	TEnumAsByte<EResourcePurity> Purity = EResourcePurity::RP_Normal;

	UPROPERTY()
	TEnumAsByte<EResourceAmount> Amount = EResourceAmount::RA_Infinite;

	UPROPERTY()
	EResourceForm ResourceForm = EResourceForm::RF_INVALID;
};

UCLASS()
class CLUSTEREDNODES_API AClusteredNodesSubsystem : public AModSubsystem, public IFGSaveInterface
{
	GENERATED_BODY()

public:
	AClusteredNodesSubsystem();

	/** Executes the early-game reroll after checking authority, authorization, and world safety. */
	bool ExecuteManualReroll(class AFGPlayerController* RequestingPlayer, const FString& RequesterName, FString& OutResult);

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
	void ActivateLinkedDepositRemoval();
	void RegisterLinkedDepositRemovalHandler();
	void UnregisterLinkedDepositRemovalHandler();
	void HandleLevelAddedToWorld(class ULevel* InLevel, class UWorld* InWorld);
	void QueueLinkedDepositsFromStreamingLevel(class ULevel* Level);
	void ProcessDeferredLinkedDepositRemoval();
	void ClearDeferredLinkedDepositRemoval();
	bool IsRerollRequesterAuthorized(class AFGPlayerController* RequestingPlayer) const;
	bool HasRerollSafetyBlockers(int32& OutOccupiedNodeCount, int32& OutRadarTowerCount) const;
	FString BuildPlannedResourceSummary() const;
	static bool IsClusteredResource(FName ResourceClass);

	UPROPERTY(SaveGame)
	int32 RandomizationSeed = 0;

	UPROPERTY(SaveGame)
	bool bClusteredNodesInitialized = false;

	/** Set only after a reroll has fully applied and verified; linked finite deposits are then removed natively. */
	UPROPERTY(SaveGame)
	bool bLinkedDepositsRemovedByReroll = false;

	bool bSeedStateHandled = false;
	bool bGenerateLayoutOnBeginPlay = false;
	bool bRerollInProgress = false;
	bool bLinkedDepositRemovalActivated = false;
	double LastRerollAttemptTime = -DBL_MAX;
	FDelegateHandle LinkedDepositLevelAddedHandle;
	TSet<FSoftObjectPath> RandomizedNodeSoftPaths;
	TSet<TWeakObjectPtr<class AFGResourceDeposit>> PendingLinkedDepositRemovals;
	FTimerHandle DeferredLinkedDepositRemovalTimerHandle;
	bool bDeferredLinkedDepositRemovalScheduled = false;

	UPROPERTY()
	TArray<FClusteredNodeData> ClusteredNodes;

	UPROPERTY()
	TArray<FClusteredNodeData> NonClusteredNodes;

	UPROPERTY()
	TArray<FClusteredNodePlannedAssignment> PlannedLayout;
};
