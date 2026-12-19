#include "ClusteredNodesSubsystem.h"

#include "Buildables/FGBuildableRadarTower.h"
#include "Buildables/FGBuildableResourceExtractorBase.h"
#include "ClusteredNodes.h"
#include "ClusteredNodesInfoCommand.h"
#include "Command/ChatCommandLibrary.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Equipment/FGResourceScanner.h"
#include "FGGameState.h"
#include "FGPlayerController.h"
#include "FGPlayerState.h"
#include "FGPortableMiner.h"
#include "FGResourceSettings.h"
#include "Misc/ScopeExit.h"
#include "Resources/FGItemDescriptor.h"
#include "Resources/FGResourceDeposit.h"
#include "TimerManager.h"
#include "UObject/UnrealType.h"

namespace ClusteredNodesSubsystemInternal
{
	class FScopedBoolReset
	{
	public:
		explicit FScopedBoolReset(bool& InValue) : Value(InValue)
		{
			Value = true;
		}

		~FScopedBoolReset()
		{
			Value = false;
		}

	private:
		bool& Value;
	};

	bool IsVectorLess(const FVector& Left, const FVector& Right)
	{
		if (Left.X != Right.X)
		{
			return Left.X < Right.X;
		}
		if (Left.Y != Right.Y)
		{
			return Left.Y < Right.Y;
		}
		return Left.Z < Right.Z;
	}

	bool IsRotatorLess(const FRotator& Left, const FRotator& Right)
	{
		if (Left.Pitch != Right.Pitch)
		{
			return Left.Pitch < Right.Pitch;
		}
		if (Left.Yaw != Right.Yaw)
		{
			return Left.Yaw < Right.Yaw;
		}
		return Left.Roll < Right.Roll;
	}

	bool IsPlannedAssignmentLess(
		const FClusteredNodePlannedAssignment& Left,
		const FClusteredNodePlannedAssignment& Right)
	{
		if (Left.DestinationLocation != Right.DestinationLocation)
		{
			return IsVectorLess(Left.DestinationLocation, Right.DestinationLocation);
		}
		if (Left.DestinationRotation != Right.DestinationRotation)
		{
			return IsRotatorLess(Left.DestinationRotation, Right.DestinationRotation);
		}
		const FString LeftResource = Left.ResourceClass.ToString();
		const FString RightResource = Right.ResourceClass.ToString();
		if (LeftResource != RightResource)
		{
			return LeftResource < RightResource;
		}
		if (Left.Purity != Right.Purity)
		{
			return Left.Purity < Right.Purity;
		}
		if (Left.Amount != Right.Amount)
		{
			return Left.Amount < Right.Amount;
		}
		if (Left.ResourceForm != Right.ResourceForm)
		{
			return static_cast<uint8>(Left.ResourceForm) < static_cast<uint8>(Right.ResourceForm);
		}
		return Left.DestinationNodePath.ToString() < Right.DestinationNodePath.ToString();
	}

	bool IsResourceNodeActorLess(const AFGResourceNode& Left, const AFGResourceNode& Right)
	{
		if (Left.GetActorLocation() != Right.GetActorLocation())
		{
			return IsVectorLess(Left.GetActorLocation(), Right.GetActorLocation());
		}
		if (Left.GetActorRotation() != Right.GetActorRotation())
		{
			return IsRotatorLess(Left.GetActorRotation(), Right.GetActorRotation());
		}
		if (Left.GetResourcePurity() != Right.GetResourcePurity())
		{
			return Left.GetResourcePurity() < Right.GetResourcePurity();
		}
		if (Left.GetResourceAmount() != Right.GetResourceAmount())
		{
			return Left.GetResourceAmount() < Right.GetResourceAmount();
		}
		if (Left.GetResourceForm() != Right.GetResourceForm())
		{
			return static_cast<uint8>(Left.GetResourceForm()) < static_cast<uint8>(Right.GetResourceForm());
		}
		return Left.GetPathName() < Right.GetPathName();
	}

	UFunction* FindZeroParamFunction(UObject* Object, const TCHAR* FunctionName)
	{
		UFunction* Function = Object ? Object->FindFunction(FunctionName) : nullptr;
		return (Function && Function->ParmsSize == 0) ? Function : nullptr;
	}

	bool TryReadPurityOverride(const AFGResourceNode* Node, EResourcePurity& OutPurityOverride)
	{
		if (!Node)
		{
			return false;
		}
		const FProperty* Property = AFGResourceNode::StaticClass()->FindPropertyByName(TEXT("mPurityOverride"));
		if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property))
		{
			OutPurityOverride = static_cast<EResourcePurity>(ByteProperty->GetPropertyValue_InContainer(Node));
			return true;
		}
		if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
		{
			if (const FNumericProperty* UnderlyingProperty = EnumProperty->GetUnderlyingProperty())
			{
				OutPurityOverride = static_cast<EResourcePurity>(
					UnderlyingProperty->GetSignedIntPropertyValue(EnumProperty->ContainerPtrToValuePtr<void>(Node)));
				return true;
			}
		}
		return false;
	}
}

AClusteredNodesSubsystem::AClusteredNodesSubsystem()
{
	PrimaryActorTick.bCanEverTick = false;
}

void AClusteredNodesSubsystem::BeginPlay()
{
	Super::BeginPlay();

	if (HasAuthority())
	{
		RegisterChatCommands();
	}

	if (HasAuthority() && !bSeedStateHandled)
	{
		InitializeSeedState();
	}
	if (HasAuthority() && bSeedStateHandled && bGenerateLayoutOnBeginPlay)
	{
		ON_SCOPE_EXIT
		{
			ReleasePlanningBuffers();
		};

		int32 OccupiedNodeCount = 0;
		int32 RadarTowerCount = 0;
		if (HasRerollSafetyBlockers(OccupiedNodeCount, RadarTowerCount))
		{
			UE_LOG(
				LogClusteredNodes,
				Warning,
				TEXT("Initial generation skipped: safety blockers detected (occupiedNodes=%d radarTowers=%d); preserving existing layout"),
				OccupiedNodeCount,
				RadarTowerCount
			);
			bGenerateLayoutOnBeginPlay = false;
			if (OccupiedNodeCount > 0 || RadarTowerCount > 0)
			{
				bAutoGenerationSkipped = true;
			}
		}
		else
		{
			const float PreviousDispersionRadius = EffectiveNonClusteredDispersionRadius;
			CollectResourceNodes();
			const int32 EligibleNodeCount = ClusteredNodes.Num() + NonClusteredNodes.Num();
			BuildPlannedLayout(RandomizationSeed);
			if (EligibleNodeCount > 0 && PlannedLayout.Num() == EligibleNodeCount)
			{
				if (ApplyPlannedLayout())
				{
					bClusteredNodesInitialized = true;
					bGenerateLayoutOnBeginPlay = false;
					InvalidateResourceScannerCaches();
				}
				else
				{
					EffectiveNonClusteredDispersionRadius = PreviousDispersionRadius;
					bGenerateLayoutOnBeginPlay = false;
				}
			}
			else if (EligibleNodeCount > 0)
			{
				EffectiveNonClusteredDispersionRadius = PreviousDispersionRadius;
				const AFGGameState* GameState = GetWorld() ? GetWorld()->GetGameState<AFGGameState>() : nullptr;
				const uint8 NativeRandomizationMode = GameState
					? static_cast<uint8>(GameState->GetNodeRandomization())
					: 0;
				UE_LOG(
					LogClusteredNodes,
					Error,
					TEXT("Initial generation skipped: planning failed for %d eligible nodes (nativeNodeRandomization=%u); save will not retry auto-generation on reload"),
					EligibleNodeCount,
					NativeRandomizationMode
				);
				bGenerateLayoutOnBeginPlay = false;
				bAutoGenerationSkipped = true;
			}
			else
			{
				EffectiveNonClusteredDispersionRadius = PreviousDispersionRadius;
				UE_LOG(
					LogClusteredNodes,
					Error,
					TEXT("Initial generation deferred: no eligible normal resource nodes found in world")
				);
				bGenerateLayoutOnBeginPlay = false;
			}
		}
	}
	if (HasAuthority() && (bClusteredNodesInitialized || bLinkedDepositsRemovedByReroll))
	{
		ActivateLinkedDepositManagement();
	}
}

void AClusteredNodesSubsystem::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnregisterLinkedDepositHandler();
	ClearDeferredLinkedDeposits();
	bInitialLinkedDepositSweepCompleted = false;
	RandomizedNodeSoftPaths.Reset();
	ReleasePlanningBuffers();

	Super::EndPlay(EndPlayReason);
}

void AClusteredNodesSubsystem::ReleasePlanningBuffers()
{
	ClusteredNodes.Reset();
	NonClusteredNodes.Reset();
	PlannedLayout.Reset();
}

void AClusteredNodesSubsystem::RegisterChatCommands()
{
	if (AChatCommandSubsystem* ChatCommands = AChatCommandSubsystem::Get(this))
	{
		ChatCommands->RegisterCommand(TEXT("ClusteredNodes"), AClusteredNodesInfoCommand::StaticClass());
	}
}

void AClusteredNodesSubsystem::PostLoadGame_Implementation(const int32 SaveVersion, const int32 GameVersion)
{
	if (HasAuthority())
	{
		InitializeSeedState();
		if (bClusteredNodesInitialized || bLinkedDepositsRemovedByReroll)
		{
			ActivateLinkedDepositManagement();
		}
	}
}

void AClusteredNodesSubsystem::InitializeSeedState()
{
	if (bSeedStateHandled)
	{
		return;
	}

	if (bClusteredNodesInitialized)
	{
		bSeedStateHandled = true;
		UE_LOG(
			LogClusteredNodes,
			Display,
			TEXT("Loaded existing save with seed: %d"),
			RandomizationSeed
		);
		UE_LOG(
			LogClusteredNodes,
			Log,
			TEXT("Existing randomized layout restored by save; skipping generation and assignment")
		);
		return;
	}

	if (bAutoGenerationSkipped)
	{
		bSeedStateHandled = true;
		UE_LOG(
			LogClusteredNodes,
			Warning,
			TEXT("Auto-generation was previously skipped for this save; preserving existing layout")
		);
		return;
	}

	bSeedStateHandled = true;
	RandomizationSeed = static_cast<int32>(FGuid::NewGuid().A);
	bGenerateLayoutOnBeginPlay = true;
	UE_LOG(
		LogClusteredNodes,
		Display,
		TEXT("Initialized new save with seed: %d"),
		RandomizationSeed
	);
}

bool AClusteredNodesSubsystem::IsClusteredResource(const FName ResourceClass)
{
	return FClusteredNodesPlanner::IsClusteredResource(ResourceClass);
}

bool AClusteredNodesSubsystem::CanDepositUseResource(const TSubclassOf<UFGResourceDescriptor> ResourceClass)
{
	if (!ResourceClass)
	{
		return false;
	}

	if (UFGItemDescriptor::GetForm(ResourceClass) != EResourceForm::RF_SOLID)
	{
		return false;
	}

	if (const UFGResourceSettings* ResourceSettings = UFGResourceSettings::Get())
	{
		if (!ResourceSettings->mResourceDepositTable.IsEmpty())
		{
			const FSoftObjectPath DesiredPath(ResourceClass.Get());
			for (const FResourceDepositPackage& Package : ResourceSettings->mResourceDepositTable)
			{
				if (Package.ResourceClass.Get() == ResourceClass
					|| (!DesiredPath.IsNull() && Package.ResourceClass.ToSoftObjectPath() == DesiredPath))
				{
					return true;
				}
			}
			return false;
		}
	}

	return true;
}

bool AClusteredNodesSubsystem::RebuildRandomizedNodeIdentitySet()
{
	RandomizedNodeSoftPaths.Reset();

	for (TActorIterator<AFGResourceNode> It(GetWorld()); It; ++It)
	{
		AFGResourceNode* ResourceNode = *It;
		if (ResourceNode
			&& ResourceNode->GetResourceNodeType() == EResourceNodeType::Node
			&& ResourceNode->GetResourceClass())
		{
			RandomizedNodeSoftPaths.Add(FSoftObjectPath(ResourceNode));
		}
	}

	if (RandomizedNodeSoftPaths.IsEmpty())
	{
		UE_LOG(LogClusteredNodes, Warning,
			TEXT("Linked-deposit management deferred: no eligible normal resource node identities loaded yet"));
		return false;
	}

	return true;
}

int32 AClusteredNodesSubsystem::DestroyLoadedLinkedDeposits(
	ULevel* Level,
	int32& OutLoadedLinkedDepositCount)
{
	OutLoadedLinkedDepositCount = 0;
	if (!HasAuthority() || RandomizedNodeSoftPaths.IsEmpty())
	{
		return 0;
	}

	int32 DestroyedDepositCount = 0;
	auto DestroyIfLinkedToRandomizedNode = [this, &OutLoadedLinkedDepositCount, &DestroyedDepositCount](AFGResourceDeposit* Deposit)
	{
		if (!IsValid(Deposit))
		{
			return;
		}

		const FSoftObjectPath LinkedNodePath = Deposit->GetResourceNodeActor().ToSoftObjectPath();
		if (!LinkedNodePath.IsNull() && RandomizedNodeSoftPaths.Contains(LinkedNodePath))
		{
			++OutLoadedLinkedDepositCount;
			if (Deposit->Destroy())
			{
				++DestroyedDepositCount;
			}
			else
			{
				UE_LOG(LogClusteredNodes, Error,
					TEXT("ClusteredNodes linked-deposit removal failed: deposit=%s"),
					*Deposit->GetPathName());
			}
		}
	};

	if (Level)
	{
		const TArray<TObjectPtr<AActor>> LevelActors = Level->Actors;
		for (AActor* Actor : LevelActors)
		{
			DestroyIfLinkedToRandomizedNode(Cast<AFGResourceDeposit>(Actor));
		}
	}
	else
	{
		for (TActorIterator<AFGResourceDeposit> It(GetWorld()); It; ++It)
		{
			DestroyIfLinkedToRandomizedNode(*It);
		}
	}

	return DestroyedDepositCount;
}

bool AClusteredNodesSubsystem::SyncSolidLinkedDeposit(
	AFGResourceDeposit* Deposit,
	const TSubclassOf<UFGResourceDescriptor> DesiredResource) const
{
	if (!IsValid(Deposit) || !DesiredResource || !CanDepositUseResource(DesiredResource))
	{
		return false;
	}

	const FIntProperty* ResourcesLeftProperty =
		FindFProperty<FIntProperty>(AFGResourceNode::StaticClass(), TEXT("mResourcesLeft"));
	const FBoolProperty* DepositEmptiedProperty =
		FindFProperty<FBoolProperty>(AFGResourceDeposit::StaticClass(), TEXT("mIsEmptied"));
	UFunction* DepositTableRepNotify = ClusteredNodesSubsystemInternal::FindZeroParamFunction(Deposit, TEXT("OnRep_ResourceDepositTableIndex"));
	UFunction* DepositResourceRepNotify = ClusteredNodesSubsystemInternal::FindZeroParamFunction(Deposit, TEXT("OnRep_ResourceClassOverride"));

	if (!ResourcesLeftProperty || !DepositEmptiedProperty || !DepositTableRepNotify || !DepositResourceRepNotify)
	{
		UE_LOG(LogClusteredNodes, Error,
			TEXT("ClusteredNodes linked deposit sync failed: deposit=%s missing reflection hook or property"),
			*Deposit->GetPathName());
		return false;
	}

	const int32 ResourcesLeft = ResourcesLeftProperty->GetPropertyValue_InContainer(Deposit);
	const bool bWasEmptied = DepositEmptiedProperty->GetPropertyValue_InContainer(Deposit);

	Deposit->SetOverrideResourceClass(DesiredResource);
	Deposit->TrySetDesiredResourceType(DesiredResource);
	Deposit->SetupResourceInfo();
	Deposit->SetResourceClassOverride(DesiredResource);

	Deposit->ProcessEvent(DepositTableRepNotify, nullptr);
	Deposit->ProcessEvent(DepositResourceRepNotify, nullptr);

	ResourcesLeftProperty->SetPropertyValue_InContainer(Deposit, ResourcesLeft);
	DepositEmptiedProperty->SetPropertyValue_InContainer(Deposit, bWasEmptied);
	if (bWasEmptied)
	{
		Deposit->PlayDepletedEffect(DesiredResource);
	}

	Deposit->FlushNetDormancy();
	Deposit->ForceNetUpdate();

	return Deposit->GetResourceClass() == DesiredResource;
}

void AClusteredNodesSubsystem::SyncLoadedLinkedDeposits(
	ULevel* Level,
	int32& OutLoadedLinkedDepositCount,
	int32& OutUpdatedCount,
	int32& OutDestroyedCount)
{
	OutLoadedLinkedDepositCount = 0;
	OutUpdatedCount = 0;
	OutDestroyedCount = 0;
	if (!HasAuthority() || RandomizedNodeSoftPaths.IsEmpty())
	{
		return;
	}

	auto SyncIfLinkedToRandomizedNode = [this, &OutLoadedLinkedDepositCount, &OutUpdatedCount, &OutDestroyedCount](AFGResourceDeposit* Deposit)
	{
		if (!IsValid(Deposit))
		{
			return;
		}

		const FSoftObjectPath LinkedNodePath = Deposit->GetResourceNodeActor().ToSoftObjectPath();
		if (LinkedNodePath.IsNull() || !RandomizedNodeSoftPaths.Contains(LinkedNodePath))
		{
			return;
		}

		++OutLoadedLinkedDepositCount;
		AFGResourceNode* ParentNode = Deposit->GetResourceNodeActor().Get();
		if (!ParentNode)
		{
			ParentNode = Deposit->GetResourceNodeActor().LoadSynchronous();
		}
		if (!IsValid(ParentNode) || ParentNode->GetResourceNodeType() != EResourceNodeType::Node)
		{
			return;
		}

		const TSubclassOf<UFGResourceDescriptor> DesiredResource = ParentNode->GetResourceClass();
		if (!DesiredResource)
		{
			return;
		}

		if (!CanDepositUseResource(DesiredResource))
		{
			if (Deposit->Destroy())
			{
				++OutDestroyedCount;
			}
			else
			{
				UE_LOG(LogClusteredNodes, Error,
					TEXT("ClusteredNodes failed to remove incompatible linked deposit=%s for non-solid resource=%s"),
					*Deposit->GetPathName(), *DesiredResource->GetName());
			}
			return;
		}

		if (Deposit->GetResourceClass() == DesiredResource)
		{
			return;
		}

		if (SyncSolidLinkedDeposit(Deposit, DesiredResource))
		{
			++OutUpdatedCount;
		}
		else
		{
			UE_LOG(LogClusteredNodes, Warning,
				TEXT("Removing linked deposit=%s after sync mismatch for resource=%s"),
				*Deposit->GetPathName(), *DesiredResource->GetName());
			if (Deposit->Destroy())
			{
				++OutDestroyedCount;
			}
		}
	};

	if (Level)
	{
		const TArray<TObjectPtr<AActor>> LevelActors = Level->Actors;
		for (AActor* Actor : LevelActors)
		{
			SyncIfLinkedToRandomizedNode(Cast<AFGResourceDeposit>(Actor));
		}
	}
	else
	{
		for (TActorIterator<AFGResourceDeposit> It(GetWorld()); It; ++It)
		{
			SyncIfLinkedToRandomizedNode(*It);
		}
	}
}

void AClusteredNodesSubsystem::RegisterLinkedDepositHandler()
{
	if (!LinkedDepositLevelAddedHandle.IsValid())
	{
		LinkedDepositLevelAddedHandle = FWorldDelegates::LevelAddedToWorld.AddUObject(
			this, &AClusteredNodesSubsystem::HandleLevelAddedToWorld);
	}
}

void AClusteredNodesSubsystem::UnregisterLinkedDepositHandler()
{
	if (LinkedDepositLevelAddedHandle.IsValid())
	{
		FWorldDelegates::LevelAddedToWorld.Remove(LinkedDepositLevelAddedHandle);
		LinkedDepositLevelAddedHandle.Reset();
	}
}

void AClusteredNodesSubsystem::ActivateLinkedDepositManagement()
{
	if (!HasAuthority() || (!bClusteredNodesInitialized && !bLinkedDepositsRemovedByReroll))
	{
		return;
	}

	RegisterLinkedDepositHandler();
	if (bInitialLinkedDepositSweepCompleted)
	{
		return;
	}

	if (!RebuildRandomizedNodeIdentitySet())
	{
		return;
	}

	if (bLinkedDepositsRemovedByReroll)
	{
		int32 LoadedLinkedDepositCount = 0;
		const int32 DestroyedDepositCount = DestroyLoadedLinkedDeposits(nullptr, LoadedLinkedDepositCount);
		UE_LOG(LogClusteredNodes, Display,
			TEXT("Linked deposits removed after reroll: loaded=%d destroyed=%d"),
			LoadedLinkedDepositCount, DestroyedDepositCount);
	}
	else
	{
		int32 LoadedLinkedDepositCount = 0;
		int32 UpdatedDepositCount = 0;
		int32 DestroyedDepositCount = 0;
		SyncLoadedLinkedDeposits(nullptr, LoadedLinkedDepositCount, UpdatedDepositCount, DestroyedDepositCount);
		if (UpdatedDepositCount > 0 || DestroyedDepositCount > 0)
		{
			UE_LOG(LogClusteredNodes, Display,
				TEXT("Linked deposits synced on load: loaded=%d updated=%d destroyedIncompatible=%d"),
				LoadedLinkedDepositCount, UpdatedDepositCount, DestroyedDepositCount);
		}
	}

	bInitialLinkedDepositSweepCompleted = true;
}

void AClusteredNodesSubsystem::HandleLevelAddedToWorld(ULevel* InLevel, UWorld* InWorld)
{
	if (!HasAuthority()
		|| (!bClusteredNodesInitialized && !bLinkedDepositsRemovedByReroll)
		|| InWorld != GetWorld()
		|| !InLevel)
	{
		return;
	}

	if (RandomizedNodeSoftPaths.IsEmpty() && !RebuildRandomizedNodeIdentitySet())
	{
		return;
	}

	if (!bInitialLinkedDepositSweepCompleted)
	{
		bInitialLinkedDepositSweepCompleted = true;
		QueueAllLoadedLinkedDeposits();
	}

	QueueLinkedDepositsFromStreamingLevel(InLevel);
}

void AClusteredNodesSubsystem::QueueLinkedDepositsFromStreamingLevel(ULevel* Level)
{
	if (!Level
		|| !HasAuthority()
		|| (!bClusteredNodesInitialized && !bLinkedDepositsRemovedByReroll)
		|| RandomizedNodeSoftPaths.IsEmpty())
	{
		return;
	}

	int32 NewlyQueuedCount = 0;
	const TArray<TObjectPtr<AActor>> LevelActors = Level->Actors;
	for (AActor* Actor : LevelActors)
	{
		AFGResourceDeposit* Deposit = Cast<AFGResourceDeposit>(Actor);
		if (!IsValid(Deposit))
		{
			continue;
		}

		const FSoftObjectPath LinkedNodePath = Deposit->GetResourceNodeActor().ToSoftObjectPath();
		if (!LinkedNodePath.IsNull() && RandomizedNodeSoftPaths.Contains(LinkedNodePath))
		{
			const TWeakObjectPtr<AFGResourceDeposit> WeakDeposit(Deposit);
			if (!PendingLinkedDeposits.Contains(WeakDeposit))
			{
				PendingLinkedDeposits.Add(WeakDeposit);
				++NewlyQueuedCount;
			}
		}
	}

	if (NewlyQueuedCount == 0)
	{
		return;
	}

	UE_LOG(LogClusteredNodes, Log,
		TEXT("Linked deposits queued after streaming: queued=%d mode=%s level=%s"),
		NewlyQueuedCount,
		bLinkedDepositsRemovedByReroll ? TEXT("remove") : TEXT("sync"),
		*Level->GetOutermost()->GetName());

	if (!bDeferredLinkedDepositProcessingScheduled && GetWorld())
	{
		bDeferredLinkedDepositProcessingScheduled = true;
		DeferredLinkedDepositTimerHandle = GetWorld()->GetTimerManager().SetTimerForNextTick(
			FTimerDelegate::CreateUObject(this, &AClusteredNodesSubsystem::ProcessDeferredLinkedDeposits));
	}
}

void AClusteredNodesSubsystem::QueueAllLoadedLinkedDeposits()
{
	if (!HasAuthority()
		|| (!bClusteredNodesInitialized && !bLinkedDepositsRemovedByReroll)
		|| RandomizedNodeSoftPaths.IsEmpty()
		|| !GetWorld())
	{
		return;
	}

	int32 NewlyQueuedCount = 0;
	for (TActorIterator<AFGResourceDeposit> It(GetWorld()); It; ++It)
	{
		AFGResourceDeposit* Deposit = *It;
		if (!IsValid(Deposit))
		{
			continue;
		}

		const FSoftObjectPath LinkedNodePath = Deposit->GetResourceNodeActor().ToSoftObjectPath();
		if (!LinkedNodePath.IsNull() && RandomizedNodeSoftPaths.Contains(LinkedNodePath))
		{
			const TWeakObjectPtr<AFGResourceDeposit> WeakDeposit(Deposit);
			if (!PendingLinkedDeposits.Contains(WeakDeposit))
			{
				PendingLinkedDeposits.Add(WeakDeposit);
				++NewlyQueuedCount;
			}
		}
	}

	if (NewlyQueuedCount > 0 && !bDeferredLinkedDepositProcessingScheduled)
	{
		bDeferredLinkedDepositProcessingScheduled = true;
		DeferredLinkedDepositTimerHandle = GetWorld()->GetTimerManager().SetTimerForNextTick(
			FTimerDelegate::CreateUObject(this, &AClusteredNodesSubsystem::ProcessDeferredLinkedDeposits));
	}
}

void AClusteredNodesSubsystem::ProcessDeferredLinkedDeposits()
{
	bDeferredLinkedDepositProcessingScheduled = false;
	DeferredLinkedDepositTimerHandle = FTimerHandle();

	TSet<TWeakObjectPtr<AFGResourceDeposit>> QueuedDeposits = MoveTemp(PendingLinkedDeposits);
	PendingLinkedDeposits.Reset();
	if (!HasAuthority()
		|| (!bClusteredNodesInitialized && !bLinkedDepositsRemovedByReroll)
		|| RandomizedNodeSoftPaths.IsEmpty())
	{
		return;
	}

	UWorld* const World = GetWorld();
	if (!World)
	{
		return;
	}

	int32 DestroyedDepositCount = 0;
	int32 UpdatedDepositCount = 0;
	for (const TWeakObjectPtr<AFGResourceDeposit>& WeakDeposit : QueuedDeposits)
	{
		AFGResourceDeposit* Deposit = WeakDeposit.Get();
		if (!IsValid(Deposit) || Deposit->GetWorld() != World)
		{
			continue;
		}

		const FSoftObjectPath LinkedNodePath = Deposit->GetResourceNodeActor().ToSoftObjectPath();
		if (LinkedNodePath.IsNull() || !RandomizedNodeSoftPaths.Contains(LinkedNodePath))
		{
			continue;
		}

		if (bLinkedDepositsRemovedByReroll)
		{
			if (Deposit->Destroy())
			{
				++DestroyedDepositCount;
			}
			continue;
		}

		AFGResourceNode* ParentNode = Deposit->GetResourceNodeActor().Get();
		if (!ParentNode)
		{
			ParentNode = Deposit->GetResourceNodeActor().LoadSynchronous();
		}
		if (!IsValid(ParentNode) || ParentNode->GetResourceNodeType() != EResourceNodeType::Node)
		{
			continue;
		}

		const TSubclassOf<UFGResourceDescriptor> DesiredResource = ParentNode->GetResourceClass();
		if (!DesiredResource)
		{
			continue;
		}

		if (!CanDepositUseResource(DesiredResource))
		{
			if (Deposit->Destroy())
			{
				++DestroyedDepositCount;
			}
		}
		else if (Deposit->GetResourceClass() != DesiredResource)
		{
			if (SyncSolidLinkedDeposit(Deposit, DesiredResource))
			{
				++UpdatedDepositCount;
			}
			else if (Deposit->Destroy())
			{
				++DestroyedDepositCount;
			}
		}
	}

	if (DestroyedDepositCount > 0 || UpdatedDepositCount > 0)
	{
		UE_LOG(LogClusteredNodes, Log,
			TEXT("Linked deposits processed after deferred streaming: mode=%s updated=%d destroyed=%d"),
			bLinkedDepositsRemovedByReroll ? TEXT("remove") : TEXT("sync"),
			UpdatedDepositCount,
			DestroyedDepositCount);
	}
}

void AClusteredNodesSubsystem::ClearDeferredLinkedDeposits()
{
	if (UWorld* World = GetWorld(); World && DeferredLinkedDepositTimerHandle.IsValid())
	{
		World->GetTimerManager().ClearTimer(DeferredLinkedDepositTimerHandle);
	}
	DeferredLinkedDepositTimerHandle = FTimerHandle();
	bDeferredLinkedDepositProcessingScheduled = false;
	PendingLinkedDeposits.Reset();
}

void AClusteredNodesSubsystem::InvalidateResourceScannerCaches() const
{
	UWorld* const World = GetWorld();
	if (!World)
	{
		return;
	}

	const FBoolProperty* NodeClustersUpToDateProperty =
		FindFProperty<FBoolProperty>(AFGResourceScanner::StaticClass(), TEXT("mNodeClustersUpToDate"));
	if (!NodeClustersUpToDateProperty)
	{
		return;
	}

	int32 InvalidatedCount = 0;
	for (TActorIterator<AFGResourceScanner> It(World); It; ++It)
	{
		AFGResourceScanner* Scanner = *It;
		if (IsValid(Scanner))
		{
			NodeClustersUpToDateProperty->SetPropertyValue_InContainer(Scanner, false);
			++InvalidatedCount;
		}
	}

	if (InvalidatedCount > 0)
	{
		UE_LOG(LogClusteredNodes, Log,
			TEXT("Invalidated %d loaded AFGResourceScanner cluster cache(s)"),
			InvalidatedCount);
	}
}

void AClusteredNodesSubsystem::CollectResourceNodes()
{
	ClusteredNodes.Reset();
	NonClusteredNodes.Reset();

	for (TActorIterator<AFGResourceNode> It(GetWorld()); It; ++It)
	{
		AFGResourceNode* ResourceNode = *It;

		if (!ResourceNode)
		{
			continue;
		}

		// Deposits, fracking satellites, and geysers are intentionally untouched.
		if (ResourceNode->GetResourceNodeType() != EResourceNodeType::Node)
		{
			continue;
		}

		if (!ResourceNode->GetResourceClass())
		{
			continue;
		}

		FClusteredNodeData NodeData;
		NodeData.NodeSoftPath = FSoftObjectPath(ResourceNode);
		NodeData.ResourceClass = ResourceNode->GetResourceClass()->GetFName();
		NodeData.Location = ResourceNode->GetActorLocation();
		NodeData.Rotation = ResourceNode->GetActorRotation();
		NodeData.Purity = ResourceNode->GetResourcePurity();
		NodeData.Amount = ResourceNode->GetResourceAmount();
		NodeData.ResourceForm = ResourceNode->GetResourceForm();

		if (IsClusteredResource(NodeData.ResourceClass))
		{
			ClusteredNodes.Add(MoveTemp(NodeData));
		}
		else
		{
			NonClusteredNodes.Add(MoveTemp(NodeData));
		}
	}

	UE_LOG(
		LogClusteredNodes,
		Log,
		TEXT("Captured %d clustered nodes and %d non-clustered nodes (%d total)"),
		ClusteredNodes.Num(),
		NonClusteredNodes.Num(),
		ClusteredNodes.Num() + NonClusteredNodes.Num()
	);

}

void AClusteredNodesSubsystem::BuildPlannedLayout(const int32 PlanningSeed)
{
	PlannedLayout.Reset();

	const FClusteredNodesPlanSettings PlanSettings;
	FClusteredNodesPlanResult PlanResult = FClusteredNodesPlanner::BuildPlan(
		ClusteredNodes,
		NonClusteredNodes,
		PlanningSeed,
		PlanSettings);

	if (!PlanResult.bSucceeded)
	{
		UE_LOG(LogClusteredNodes, Error,
			TEXT("Planning conflict: %s"),
			*PlanResult.FailureReason);
		return;
	}

	PlannedLayout = MoveTemp(PlanResult.PlannedLayout);
	EffectiveNonClusteredDispersionRadius = PlanResult.EffectiveNonClusteredDispersionRadius;
	UE_LOG(LogClusteredNodes, Display,
		TEXT("Cluster exclusion validated: radius=%.0f components=%d assignments=%d"),
		PlanSettings.ClusterGroupingRadius, PlanResult.DestinationComponentCount, PlannedLayout.Num());
	UE_LOG(LogClusteredNodes, Display,
		TEXT("Non-clustered dispersion validated: targetRadius=%.0f effectiveRadius=%.0f resources=%d assignments=%d"),
		PlanSettings.NonClusteredDispersionRadius, PlanResult.EffectiveNonClusteredDispersionRadius,
		PlanResult.NonClusteredResourceCount, PlanResult.NonClusteredDestinationCount);
	UE_LOG(LogClusteredNodes, Display,
		TEXT("Cluster-site reservation validated: clusterSites=%d clusterDestinations=%d singletonDestinations=%d"),
		PlanResult.MultiNodeComponentCount, PlanResult.ClusterDestinationCount, PlanResult.SingletonComponentCount);
}

bool AClusteredNodesSubsystem::ApplyPlannedLayout(
	FString* OutLinkedDepositSummary,
	const bool bUpdateLinkedDeposits)
{
	if (!HasAuthority())
	{
		return false;
	}

	constexpr double LocationTolerance = 1.0;
	constexpr double RotationTolerance = 0.01;

	TMultiMap<AFGResourceNode*, AFGResourceDeposit*> LinkedDepositsByNode;
	TSet<AFGResourceDeposit*> LinkedDeposits;
	if (bUpdateLinkedDeposits)
	{
		for (TActorIterator<AFGResourceDeposit> It(GetWorld()); It; ++It)
		{
			AFGResourceDeposit* Deposit = *It;
			AFGResourceNode* LinkedNode = Deposit ? Deposit->GetResourceNodeActor().LoadSynchronous() : nullptr;
			if (LinkedNode && LinkedNode->GetResourceNodeType() == EResourceNodeType::Node)
			{
				LinkedDepositsByNode.Add(LinkedNode, Deposit);
				LinkedDeposits.Add(Deposit);
			}
		}
	}

	struct FUntouchedNodeState
	{
		AFGResourceNode* Actor = nullptr;
		FName ResourceClass = NAME_None;
		EResourcePurity Purity = EResourcePurity::RP_Normal;
		FTransform Transform;
	};

	TArray<AFGResourceNode*> EligibleActors;
	TArray<FUntouchedNodeState> UntouchedNodeStates;
	for (TActorIterator<AFGResourceNode> It(GetWorld()); It; ++It)
	{
		AFGResourceNode* ResourceNode = *It;
		if (ResourceNode
			&& ResourceNode->GetResourceNodeType() == EResourceNodeType::Node
			&& ResourceNode->GetResourceClass())
		{
			EligibleActors.Add(ResourceNode);
		}
		else if (ResourceNode && !LinkedDeposits.Contains(Cast<AFGResourceDeposit>(ResourceNode)))
		{
			FUntouchedNodeState& State = UntouchedNodeStates.AddDefaulted_GetRef();
			State.Actor = ResourceNode;
			State.ResourceClass = ResourceNode->GetResourceClass()
				? ResourceNode->GetResourceClass()->GetFName()
				: NAME_None;
			State.Purity = ResourceNode->GetResourcePurity();
			State.Transform = ResourceNode->GetActorTransform();
		}
	}
	EligibleActors.Sort([](const AFGResourceNode& Left, const AFGResourceNode& Right)
	{
		return ClusteredNodesSubsystemInternal::IsResourceNodeActorLess(Left, Right);
	});

	const int32 ExpectedNodeCount = EligibleActors.Num();
	if (ExpectedNodeCount == 0 || PlannedLayout.Num() != ExpectedNodeCount)
	{
		UE_LOG(LogClusteredNodes, Error,
			TEXT("ClusteredNodes assignment aborted: expected=%d nodes=%d assignments=%d"),
			ExpectedNodeCount, EligibleActors.Num(), PlannedLayout.Num());
		return false;
	}

	TMap<FName, TSubclassOf<UFGResourceDescriptor>> ResourceClasses;
	TMap<FString, int32> BaselinePurityCounts;
	TMap<FSoftObjectPath, AFGResourceNode*> EligibleActorsByPath;
	EligibleActorsByPath.Reserve(ExpectedNodeCount);
	auto MakeResourcePurityKey = [](const FName ResourceClass, const EResourcePurity Purity)
	{
		return FString::Printf(TEXT("%s|%u"), *ResourceClass.ToString(), static_cast<uint8>(Purity));
	};
	for (AFGResourceNode* Actor : EligibleActors)
	{
		ResourceClasses.FindOrAdd(Actor->GetResourceClass()->GetFName()) = Actor->GetResourceClass();
		BaselinePurityCounts.FindOrAdd(MakeResourcePurityKey(
			Actor->GetResourceClass()->GetFName(), Actor->GetResourcePurity()))++;
		EligibleActorsByPath.Add(FSoftObjectPath(Actor), Actor);
	}

	TArray<FClusteredNodePlannedAssignment> SortedAssignments = PlannedLayout;
	SortedAssignments.Sort(ClusteredNodesSubsystemInternal::IsPlannedAssignmentLess);

	struct FValidatedAssignment
	{
		AFGResourceNode* DestinationNode = nullptr;
		TSubclassOf<UFGResourceDescriptor> PlannedResourceClass;
		FClusteredNodePlannedAssignment Assignment;
		FTransform AuthoredTransform;
	};

	TSet<AFGResourceNode*> UsedDestinationNodes;
	UsedDestinationNodes.Reserve(ExpectedNodeCount);
	TArray<FValidatedAssignment> ValidatedAssignments;
	ValidatedAssignments.Reserve(ExpectedNodeCount);

	for (const FClusteredNodePlannedAssignment& Assignment : SortedAssignments)
	{
		const TSubclassOf<UFGResourceDescriptor>* PlannedResourceClass = ResourceClasses.Find(Assignment.ResourceClass);
		if (!PlannedResourceClass || !*PlannedResourceClass
			|| !(*PlannedResourceClass)->IsChildOf(UFGResourceDescriptor::StaticClass()))
		{
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment aborted: unresolved resource class=%s destination=%s"),
				*Assignment.ResourceClass.ToString(), *Assignment.DestinationLocation.ToCompactString());
			return false;
		}

		if (Assignment.DestinationNodePath.IsNull())
		{
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment aborted: missing DestinationNodePath at location=%s resource=%s"),
				*Assignment.DestinationLocation.ToCompactString(), *Assignment.ResourceClass.ToString());
			return false;
		}

		AFGResourceNode* const* FoundNode = EligibleActorsByPath.Find(Assignment.DestinationNodePath);
		AFGResourceNode* DestinationNode = FoundNode ? *FoundNode : nullptr;
		if (!DestinationNode)
		{
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment aborted: no eligible node for path=%s location=%s resource=%s purity=%d"),
				*Assignment.DestinationNodePath.ToString(), *Assignment.DestinationLocation.ToCompactString(),
				*Assignment.ResourceClass.ToString(), static_cast<uint8>(Assignment.Purity.GetValue()));
			return false;
		}

		if (UsedDestinationNodes.Contains(DestinationNode))
		{
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment aborted: duplicate destination path=%s location=%s"),
				*Assignment.DestinationNodePath.ToString(), *Assignment.DestinationLocation.ToCompactString());
			return false;
		}

		if (!DestinationNode->GetActorLocation().Equals(Assignment.DestinationLocation, LocationTolerance)
			|| !DestinationNode->GetActorRotation().Equals(Assignment.DestinationRotation, RotationTolerance))
		{
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment aborted: node transform drifted for path=%s expectedLocation=%s actualLocation=%s"),
				*Assignment.DestinationNodePath.ToString(),
				*Assignment.DestinationLocation.ToCompactString(),
				*DestinationNode->GetActorLocation().ToCompactString());
			return false;
		}

		UsedDestinationNodes.Add(DestinationNode);
		FValidatedAssignment& Validated = ValidatedAssignments.AddDefaulted_GetRef();
		Validated.DestinationNode = DestinationNode;
		Validated.PlannedResourceClass = *PlannedResourceClass;
		Validated.Assignment = Assignment;
		Validated.AuthoredTransform = DestinationNode->GetActorTransform();
	}

	if (ValidatedAssignments.Num() != ExpectedNodeCount || UsedDestinationNodes.Num() != ExpectedNodeCount)
	{
		UE_LOG(LogClusteredNodes, Error,
			TEXT("ClusteredNodes assignment aborted: incomplete destination mapping nodes=%d assignments=%d"),
			UsedDestinationNodes.Num(), ValidatedAssignments.Num());
		return false;
	}

	const FIntProperty* ResourcesLeftProperty = bUpdateLinkedDeposits
		? FindFProperty<FIntProperty>(AFGResourceNode::StaticClass(), TEXT("mResourcesLeft"))
		: nullptr;
	const FBoolProperty* DepositEmptiedProperty = bUpdateLinkedDeposits
		? FindFProperty<FBoolProperty>(AFGResourceDeposit::StaticClass(), TEXT("mIsEmptied"))
		: nullptr;
	const FIntProperty* DepositTableIndexProperty = bUpdateLinkedDeposits
		? FindFProperty<FIntProperty>(AFGResourceDeposit::StaticClass(), TEXT("mResourceDepositTableIndex"))
		: nullptr;

	// All mutation paths below are void APIs. Verify their required local visual/replication hooks
	// and capture pre-mutation snapshots before changing the first node so any verification failure
	// can cleanly roll back without leaving a partially applied layout.
	bool bHasCompatibleLinkedDeposits = false;
	for (const FValidatedAssignment& Validated : ValidatedAssignments)
	{
		if (!ClusteredNodesSubsystemInternal::FindZeroParamFunction(Validated.DestinationNode, TEXT("OnRep_ResourceClassOverride")))
		{
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment aborted: node=%s is missing zero-param OnRep_ResourceClassOverride"),
				*Validated.DestinationNode->GetPathName());
			return false;
		}

		if (bUpdateLinkedDeposits && CanDepositUseResource(Validated.PlannedResourceClass))
		{
			TArray<AFGResourceDeposit*> NodeDeposits;
			LinkedDepositsByNode.MultiFind(Validated.DestinationNode, NodeDeposits);
			for (AFGResourceDeposit* Deposit : NodeDeposits)
			{
				bHasCompatibleLinkedDeposits = true;
				if (!IsValid(Deposit)
					|| !ClusteredNodesSubsystemInternal::FindZeroParamFunction(Deposit, TEXT("OnRep_ResourceDepositTableIndex"))
					|| !ClusteredNodesSubsystemInternal::FindZeroParamFunction(Deposit, TEXT("OnRep_ResourceClassOverride")))
				{
					UE_LOG(LogClusteredNodes, Error,
						TEXT("ClusteredNodes assignment aborted: linked deposit=%s node=%s lacks a required zero-param refresh path"),
						Deposit ? *Deposit->GetPathName() : TEXT("null"),
						*Validated.DestinationNode->GetPathName());
					return false;
				}
			}
		}
	}

	if (bUpdateLinkedDeposits && bHasCompatibleLinkedDeposits
		&& (!ResourcesLeftProperty || !DepositEmptiedProperty || !DepositTableIndexProperty))
	{
		UE_LOG(LogClusteredNodes, Error,
			TEXT("ClusteredNodes assignment aborted: required deposit reflection properties missing (mResourcesLeft=%s mIsEmptied=%s mResourceDepositTableIndex=%s)"),
			ResourcesLeftProperty ? TEXT("valid") : TEXT("missing"),
			DepositEmptiedProperty ? TEXT("valid") : TEXT("missing"),
			DepositTableIndexProperty ? TEXT("valid") : TEXT("missing"));
		return false;
	}

	struct FNodeRollbackSnapshot
	{
		AFGResourceNode* Node = nullptr;
		TSubclassOf<UFGResourceDescriptor> PreviousResourceClassOverride;
		EResourcePurity PreviousPurityOverride = EResourcePurity::RP_MAX;
	};

	struct FDepositRollbackSnapshot
	{
		AFGResourceDeposit* Deposit = nullptr;
		TSubclassOf<UFGResourceDescriptor> PreviousOverrideResourceClass;
		TSubclassOf<UFGResourceDescriptor> PreviousResourceClassOverride;
		int32 PreviousDepositTableIndex = INDEX_NONE;
		int32 PreviousResourcesLeft = 0;
		bool bPreviousIsEmptied = false;
	};

	TArray<FNodeRollbackSnapshot> NodeSnapshots;
	NodeSnapshots.Reserve(ExpectedNodeCount);
	TArray<FDepositRollbackSnapshot> DepositSnapshots;
	TArray<AFGResourceDeposit*> LinkedDepositsToDestroyAfterCommit;

	for (const FValidatedAssignment& Validated : ValidatedAssignments)
	{
		FNodeRollbackSnapshot& NodeSnapshot = NodeSnapshots.AddDefaulted_GetRef();
		NodeSnapshot.Node = Validated.DestinationNode;
		NodeSnapshot.PreviousResourceClassOverride = Validated.DestinationNode->GetResourceClassOverride();
		EResourcePurity PreviousPurityOverride = EResourcePurity::RP_MAX;
		if (!ClusteredNodesSubsystemInternal::TryReadPurityOverride(Validated.DestinationNode, PreviousPurityOverride))
		{
			PreviousPurityOverride = Validated.DestinationNode->GetResourcePurity();
		}
		NodeSnapshot.PreviousPurityOverride = PreviousPurityOverride;

		if (bUpdateLinkedDeposits)
		{
			TArray<AFGResourceDeposit*> NodeDeposits;
			LinkedDepositsByNode.MultiFind(Validated.DestinationNode, NodeDeposits);
			if (CanDepositUseResource(Validated.PlannedResourceClass))
			{
				for (AFGResourceDeposit* Deposit : NodeDeposits)
				{
					FDepositRollbackSnapshot& DepositSnapshot = DepositSnapshots.AddDefaulted_GetRef();
					DepositSnapshot.Deposit = Deposit;
					DepositSnapshot.PreviousOverrideResourceClass = Deposit->mOverrideResourceClass;
					DepositSnapshot.PreviousResourceClassOverride = Deposit->GetResourceClassOverride();
					DepositSnapshot.PreviousDepositTableIndex =
						DepositTableIndexProperty->GetPropertyValue_InContainer(Deposit);
					DepositSnapshot.PreviousResourcesLeft =
						ResourcesLeftProperty->GetPropertyValue_InContainer(Deposit);
					DepositSnapshot.bPreviousIsEmptied =
						DepositEmptiedProperty->GetPropertyValue_InContainer(Deposit);
				}
			}
			else
			{
				for (AFGResourceDeposit* Deposit : NodeDeposits)
				{
					if (IsValid(Deposit))
					{
						LinkedDepositsToDestroyAfterCommit.AddUnique(Deposit);
					}
				}
			}
		}
	}

	auto RollbackAppliedMutations = [&NodeSnapshots, &DepositSnapshots, ResourcesLeftProperty, DepositEmptiedProperty, DepositTableIndexProperty]()
	{
		for (const FNodeRollbackSnapshot& Snapshot : NodeSnapshots)
		{
			if (!IsValid(Snapshot.Node))
			{
				continue;
			}
			Snapshot.Node->SetResourceClassOverride(Snapshot.PreviousResourceClassOverride);
			Snapshot.Node->SetResourcePurityOverride(Snapshot.PreviousPurityOverride);
			if (UFunction* RepNotify = ClusteredNodesSubsystemInternal::FindZeroParamFunction(Snapshot.Node, TEXT("OnRep_ResourceClassOverride")))
			{
				Snapshot.Node->ProcessEvent(RepNotify, nullptr);
			}
			Snapshot.Node->FlushNetDormancy();
			Snapshot.Node->ForceNetUpdate();
		}

		for (const FDepositRollbackSnapshot& Snapshot : DepositSnapshots)
		{
			if (!IsValid(Snapshot.Deposit))
			{
				continue;
			}
			Snapshot.Deposit->SetOverrideResourceClass(Snapshot.PreviousOverrideResourceClass);
			if (DepositTableIndexProperty)
			{
				DepositTableIndexProperty->SetPropertyValue_InContainer(
					Snapshot.Deposit, Snapshot.PreviousDepositTableIndex);
			}
			Snapshot.Deposit->SetResourceClassOverride(Snapshot.PreviousResourceClassOverride);
			if (UFunction* TableRepNotify = ClusteredNodesSubsystemInternal::FindZeroParamFunction(Snapshot.Deposit, TEXT("OnRep_ResourceDepositTableIndex")))
			{
				Snapshot.Deposit->ProcessEvent(TableRepNotify, nullptr);
			}
			if (UFunction* ClassRepNotify = ClusteredNodesSubsystemInternal::FindZeroParamFunction(Snapshot.Deposit, TEXT("OnRep_ResourceClassOverride")))
			{
				Snapshot.Deposit->ProcessEvent(ClassRepNotify, nullptr);
			}
			if (ResourcesLeftProperty)
			{
				ResourcesLeftProperty->SetPropertyValue_InContainer(Snapshot.Deposit, Snapshot.PreviousResourcesLeft);
			}
			if (DepositEmptiedProperty)
			{
				DepositEmptiedProperty->SetPropertyValue_InContainer(Snapshot.Deposit, Snapshot.bPreviousIsEmptied);
			}
			Snapshot.Deposit->FlushNetDormancy();
			Snapshot.Deposit->ForceNetUpdate();
		}
	};

	UE_LOG(LogClusteredNodes, Log, TEXT("Assignment validated: nodes=%d assignments=%d"),
		ExpectedNodeCount, ValidatedAssignments.Num());

	int32 SuccessfulAssignments = 0;
	int32 FailedAssignments = 0;
	int32 LocalResourceRepNotifyFailures = 0;
	int32 LinkedDepositCount = 0;
	int32 LinkedDepositsResourceUpdated = 0;
	int32 LinkedDepositsScheduledForRemoval = 0;
	int32 LinkedDepositFailures = 0;
	TMap<FName, int32> AppliedCountsByResource;

	for (FValidatedAssignment& Validated : ValidatedAssignments)
	{
		AFGResourceNode* DestinationNode = Validated.DestinationNode;
		DestinationNode->SetResourceClassOverride(Validated.PlannedResourceClass);
		DestinationNode->SetResourcePurityOverride(Validated.Assignment.Purity.GetValue());
		UFunction* ResourceClassRepNotify = ClusteredNodesSubsystemInternal::FindZeroParamFunction(DestinationNode, TEXT("OnRep_ResourceClassOverride"));
		if (ResourceClassRepNotify)
		{
			DestinationNode->ProcessEvent(ResourceClassRepNotify, nullptr);
		}
		else
		{
			++LocalResourceRepNotifyFailures;
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes local resource RepNotify failed: node=%s class=%s resource=%s reason=zero-param function not found"),
				*DestinationNode->GetPathName(), *DestinationNode->GetClass()->GetPathName(),
				*Validated.Assignment.ResourceClass.ToString());
		}
		DestinationNode->FlushNetDormancy();
		DestinationNode->ForceNetUpdate();

		const bool bAssignmentSucceeded =
			DestinationNode->GetResourceClass() == Validated.PlannedResourceClass
			&& DestinationNode->GetResourcePurity() == Validated.Assignment.Purity.GetValue();
		if (bAssignmentSucceeded)
		{
			++SuccessfulAssignments;
			AppliedCountsByResource.FindOrAdd(Validated.Assignment.ResourceClass)++;
		}
		else
		{
			++FailedAssignments;
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment failed: node=%s destination=%s expectedResource=%s actualResource=%s expectedPurity=%d actualPurity=%d"),
				*DestinationNode->GetPathName(), *Validated.Assignment.DestinationLocation.ToCompactString(),
				*Validated.Assignment.ResourceClass.ToString(),
				DestinationNode->GetResourceClass() ? *DestinationNode->GetResourceClass()->GetName() : TEXT("null"),
				static_cast<uint8>(Validated.Assignment.Purity.GetValue()),
				static_cast<uint8>(DestinationNode->GetResourcePurity()));
		}

		if (bUpdateLinkedDeposits)
		{
			TArray<AFGResourceDeposit*> NodeDeposits;
			LinkedDepositsByNode.MultiFind(DestinationNode, NodeDeposits);
			const bool bResourceSupportsDeposit = CanDepositUseResource(Validated.PlannedResourceClass);
			for (AFGResourceDeposit* Deposit : NodeDeposits)
			{
				++LinkedDepositCount;
				if (!bResourceSupportsDeposit)
				{
					++LinkedDepositsScheduledForRemoval;
					continue;
				}

				const FName OriginalDepositResource = Deposit->GetResourceClass()
					? Deposit->GetResourceClass()->GetFName()
					: NAME_None;
				if (SyncSolidLinkedDeposit(Deposit, Validated.PlannedResourceClass))
				{
					++LinkedDepositsResourceUpdated;
				}
				else
				{
					++LinkedDepositFailures;
					UE_LOG(LogClusteredNodes, Error,
						TEXT("ClusteredNodes linked deposit update failed: deposit=%s node=%s originalResource=%s desiredResource=%s effectiveResource=%s mResourcesLeft=%d mIsEmptied=%s"),
						*Deposit->GetPathName(), *DestinationNode->GetPathName(),
						*OriginalDepositResource.ToString(),
						*Validated.Assignment.ResourceClass.ToString(),
						Deposit->GetResourceClass() ? *Deposit->GetResourceClass()->GetName() : TEXT("null"),
						ResourcesLeftProperty ? ResourcesLeftProperty->GetPropertyValue_InContainer(Deposit) : 0,
						Deposit->IsDepositEmpty() ? TEXT("true") : TEXT("false"));
				}
			}
		}
	}

	if (bUpdateLinkedDeposits)
	{
		UE_LOG(LogClusteredNodes, Display,
			TEXT("Linked deposits updated: linked=%d moved=0 resourceUpdated=%d incompatiblePendingRemoval=%d failed=%d"),
			LinkedDepositCount, LinkedDepositsResourceUpdated, LinkedDepositsScheduledForRemoval, LinkedDepositFailures);
		if (OutLinkedDepositSummary)
		{
			*OutLinkedDepositSummary = FString::Printf(
				TEXT("linked deposits=%d updated=%d incompatibleRemoved=%d failed=%d"),
				LinkedDepositCount, LinkedDepositsResourceUpdated, LinkedDepositsScheduledForRemoval, LinkedDepositFailures);
		}
	}
	else if (OutLinkedDepositSummary)
	{
		*OutLinkedDepositSummary = TEXT("linked deposits pending post-success removal");
	}
	UE_LOG(LogClusteredNodes, Display, TEXT("Assignment applied: nodes=%d failed=%d"),
		SuccessfulAssignments, FailedAssignments);

	TArray<FName> AppliedResourceClasses;
	AppliedCountsByResource.GetKeys(AppliedResourceClasses);
	AppliedResourceClasses.Sort([](const FName Left, const FName Right)
	{
		return Left.ToString() < Right.ToString();
	});
	for (const FName ResourceClass : AppliedResourceClasses)
	{
		UE_LOG(LogClusteredNodes, Log, TEXT("Assignment resource: resource=%s count=%d"),
			*ResourceClass.ToString(), AppliedCountsByResource.FindChecked(ResourceClass));
	}

	TArray<AFGResourceNode*> ActorsAfterAssignment;
	TMap<FString, int32> PurityCountsAfterAssignment;
	for (TActorIterator<AFGResourceNode> It(GetWorld()); It; ++It)
	{
		AFGResourceNode* ResourceNode = *It;
		if (ResourceNode
			&& ResourceNode->GetResourceNodeType() == EResourceNodeType::Node
			&& ResourceNode->GetResourceClass())
		{
			ActorsAfterAssignment.Add(ResourceNode);
			PurityCountsAfterAssignment.FindOrAdd(MakeResourcePurityKey(
				ResourceNode->GetResourceClass()->GetFName(), ResourceNode->GetResourcePurity()))++;
		}
	}

	bool bAssignmentsMatch = true;
	bool bAuthoredTransformsPreserved = true;
	for (const FValidatedAssignment& Validated : ValidatedAssignments)
	{
		if (Validated.DestinationNode->GetResourceClass() != Validated.PlannedResourceClass
			|| Validated.DestinationNode->GetResourcePurity() != Validated.Assignment.Purity.GetValue())
		{
			bAssignmentsMatch = false;
		}
		if (!Validated.DestinationNode->GetActorTransform().Equals(Validated.AuthoredTransform, LocationTolerance))
		{
			bAuthoredTransformsPreserved = false;
			UE_LOG(LogClusteredNodes, Error,
				TEXT("ClusteredNodes assignment verification failed: node=%s authoredTransform=%s actualTransform=%s reason=authored transform changed"),
				*Validated.DestinationNode->GetPathName(), *Validated.AuthoredTransform.ToHumanReadableString(),
				*Validated.DestinationNode->GetActorTransform().ToHumanReadableString());
		}
	}

	bool bCountsMatch = BaselinePurityCounts.Num() == PurityCountsAfterAssignment.Num();
	if (bCountsMatch)
	{
		for (const TPair<FString, int32>& Pair : BaselinePurityCounts)
		{
			const int32* CurrentCount = PurityCountsAfterAssignment.Find(Pair.Key);
			if (!CurrentCount || *CurrentCount != Pair.Value)
			{
				bCountsMatch = false;
				break;
			}
		}
	}

	bool bUntouchedNodesPreserved = true;
	for (const FUntouchedNodeState& State : UntouchedNodeStates)
	{
		if (!IsValid(State.Actor)
			|| State.Actor->GetResourceNodeType() == EResourceNodeType::Node
			|| (State.Actor->GetResourceClass() ? State.Actor->GetResourceClass()->GetFName() : NAME_None) != State.ResourceClass
			|| State.Actor->GetResourcePurity() != State.Purity
			|| !State.Actor->GetActorTransform().Equals(State.Transform, LocationTolerance))
		{
			bUntouchedNodesPreserved = false;
			break;
		}
	}

	if (ActorsAfterAssignment.Num() == ExpectedNodeCount
		&& bAssignmentsMatch
		&& bAuthoredTransformsPreserved
		&& bCountsMatch
		&& bUntouchedNodesPreserved
		&& SuccessfulAssignments == ExpectedNodeCount
		&& FailedAssignments == 0
		&& LocalResourceRepNotifyFailures == 0
		&& LinkedDepositFailures == 0)
	{
		int32 DestroyedIncompatibleDeposits = 0;
		for (AFGResourceDeposit* IncompatibleDeposit : LinkedDepositsToDestroyAfterCommit)
		{
			if (IsValid(IncompatibleDeposit) && IncompatibleDeposit->Destroy())
			{
				++DestroyedIncompatibleDeposits;
			}
		}
		if (DestroyedIncompatibleDeposits > 0)
		{
			UE_LOG(LogClusteredNodes, Display,
				TEXT("Removed %d linked deposit(s) whose randomized destination does not support finite deposits"),
				DestroyedIncompatibleDeposits);
		}
		UE_LOG(LogClusteredNodes, Display, TEXT("Assignment verification succeeded"));
		return true;
	}
	else
	{
		UE_LOG(LogClusteredNodes, Error,
			TEXT("ClusteredNodes assignment verification failed: nodes=%d assignments=%s authoredTransforms=%s resourcePurityCounts=%s untouchedNodeTypes=%s applied=%d failed=%d repNotifyFailures=%d depositFailures=%d; rolling back %d nodes and %d deposits"),
			ActorsAfterAssignment.Num(), bAssignmentsMatch ? TEXT("valid") : TEXT("invalid"),
			bAuthoredTransformsPreserved ? TEXT("valid") : TEXT("invalid"),
			bCountsMatch ? TEXT("valid") : TEXT("invalid"),
			bUntouchedNodesPreserved ? TEXT("valid") : TEXT("invalid"),
			SuccessfulAssignments, FailedAssignments, LocalResourceRepNotifyFailures, LinkedDepositFailures,
			NodeSnapshots.Num(), DepositSnapshots.Num());
		RollbackAppliedMutations();
	}
	return false;
}

bool AClusteredNodesSubsystem::IsRerollRequesterAuthorized(
	AFGPlayerController* RequestingPlayer,
	const bool bIsPlayerSender) const
{
	// Non-player command senders (such as dedicated server console / RCON) are trusted when executing on authority.
	if (!bIsPlayerSender)
	{
		return HasAuthority() && RequestingPlayer == nullptr;
	}

	if (!RequestingPlayer)
	{
		return false;
	}

	// Standalone and the listen-server host are local authoritative players. Remote clients
	// and dedicated-server players require Satisfactory's replicated server-admin state.
	const ENetMode NetMode = GetNetMode();
	if (NetMode == NM_Standalone || (NetMode == NM_ListenServer && RequestingPlayer->IsLocalController()))
	{
		return RequestingPlayer->IsLocalController();
	}

	const AFGPlayerState* PlayerState = RequestingPlayer->GetPlayerState<AFGPlayerState>();
	return PlayerState && PlayerState->IsServerAdmin();
}

bool AClusteredNodesSubsystem::HasRerollSafetyBlockers(int32& OutOccupiedNodeCount, int32& OutRadarTowerCount) const
{
	OutOccupiedNodeCount = 0;
	OutRadarTowerCount = 0;

	TSet<const AFGResourceNode*> RandomizedDestinationNodes;
	TSet<const AFGResourceNode*> OccupiedNodes;
	for (TActorIterator<AFGResourceNode> It(GetWorld()); It; ++It)
	{
		const AFGResourceNode* ResourceNode = *It;
		if (ResourceNode
			&& ResourceNode->GetResourceNodeType() == EResourceNodeType::Node
			&& ResourceNode->GetResourceClass())
		{
			RandomizedDestinationNodes.Add(ResourceNode);
			if (ResourceNode->IsOccupied())
			{
				OccupiedNodes.Add(ResourceNode);
			}
		}
	}

	if (RandomizedDestinationNodes.IsEmpty())
	{
		UE_LOG(LogClusteredNodes, Error,
			TEXT("ClusteredNodes reroll safety preflight failed: no eligible normal resource destinations found"));
		return true;
	}

	for (TActorIterator<AFGBuildableResourceExtractorBase> It(GetWorld()); It; ++It)
	{
		const AFGBuildableResourceExtractorBase* Extractor = *It;
		if (!Extractor)
		{
			continue;
		}

		const AFGResourceNode* ExtractedNode = Cast<AFGResourceNode>(Extractor->GetExtractableResource().GetObject());
		if (!ExtractedNode)
		{
			ExtractedNode = Extractor->GetResourceNode();
		}
		if (RandomizedDestinationNodes.Contains(ExtractedNode))
		{
			OccupiedNodes.Add(ExtractedNode);
		}
	}

	for (TActorIterator<AFGPortableMiner> It(GetWorld()); It; ++It)
	{
		const AFGPortableMiner* PortableMiner = *It;
		if (PortableMiner && RandomizedDestinationNodes.Contains(PortableMiner->mExtractResourceNode))
		{
			OccupiedNodes.Add(PortableMiner->mExtractResourceNode);
		}
	}

	for (TActorIterator<AFGBuildableRadarTower> It(GetWorld()); It; ++It)
	{
		if (*It)
		{
			++OutRadarTowerCount;
		}
	}

	OutOccupiedNodeCount = OccupiedNodes.Num();
	return OutOccupiedNodeCount != 0 || OutRadarTowerCount != 0;
}

FString AClusteredNodesSubsystem::BuildPlannedResourceSummary() const
{
	TMap<FName, int32> PlannedCounts;
	for (const FClusteredNodePlannedAssignment& Assignment : PlannedLayout)
	{
		PlannedCounts.FindOrAdd(Assignment.ResourceClass)++;
	}

	TArray<FName> ResourceClasses;
	PlannedCounts.GetKeys(ResourceClasses);
	ResourceClasses.Sort([](const FName Left, const FName Right)
	{
		return Left.ToString() < Right.ToString();
	});

	TArray<FString> Parts;
	for (const FName ResourceClass : ResourceClasses)
	{
		Parts.Add(FString::Printf(TEXT("%s=%d"), *ResourceClass.ToString(), PlannedCounts.FindChecked(ResourceClass)));
	}
	return FString::Join(Parts, TEXT(", "));
}

FString AClusteredNodesSubsystem::BuildWorldStatusSummary() const
{
	const TCHAR* StatusText = TEXT("uninitialized");
	if (bClusteredNodesInitialized)
	{
		StatusText = TEXT("initialized");
	}
	else if (bAutoGenerationSkipped)
	{
		StatusText = TEXT("skipped (preserving existing layout)");
	}

	const TCHAR* DepositPolicyText = bLinkedDepositsRemovedByReroll
		? TEXT("removed by reroll")
		: TEXT("synced on solid nodes");

	TMap<FName, int32> LiveResourceCounts;
	int32 TotalNormalNodes = 0;
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AFGResourceNode> It(World); It; ++It)
		{
			const AFGResourceNode* ResourceNode = *It;
			if (ResourceNode
				&& ResourceNode->GetResourceNodeType() == EResourceNodeType::Node
				&& ResourceNode->GetResourceClass())
			{
				++TotalNormalNodes;
				LiveResourceCounts.FindOrAdd(ResourceNode->GetResourceClass()->GetFName())++;
			}
		}
	}

	TArray<FName> ResourceClasses;
	LiveResourceCounts.GetKeys(ResourceClasses);
	ResourceClasses.Sort([](const FName Left, const FName Right)
	{
		return Left.ToString() < Right.ToString();
	});

	TArray<FString> Parts;
	Parts.Reserve(ResourceClasses.Num());
	for (const FName ResourceClass : ResourceClasses)
	{
		Parts.Add(FString::Printf(TEXT("%s=%d"), *ResourceClass.ToString(), LiveResourceCounts.FindChecked(ResourceClass)));
	}

	const FClusteredNodesPlanSettings DefaultSettings;
	const float ReportedDispersionMeters = (EffectiveNonClusteredDispersionRadius > 0.0f
		? EffectiveNonClusteredDispersionRadius
		: DefaultSettings.NonClusteredDispersionRadius) / 100.0f;

	return FString::Printf(
		TEXT("ClusteredNodes: status=%s; seed=%d; nodes=%d; clusterRadius=%.0fm; dispersionRadius=%.0fm; linkedDeposits=%s; resources=[%s]"),
		StatusText,
		RandomizationSeed,
		TotalNormalNodes,
		DefaultSettings.ClusterGroupingRadius / 100.0f,
		ReportedDispersionMeters,
		DepositPolicyText,
		*FString::Join(Parts, TEXT(", ")));
}

bool AClusteredNodesSubsystem::ExecuteManualReroll(
	AFGPlayerController* RequestingPlayer,
	const FString& RequesterName,
	FString& OutResult,
	const bool bIsPlayerSender,
	const TOptional<int32> RequestedSeed)
{
	if (!HasAuthority())
	{
		OutResult = TEXT("ClusteredNodes reroll refused: command must execute on the server.");
		UE_LOG(LogClusteredNodes, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}
	if (!IsRerollRequesterAuthorized(RequestingPlayer, bIsPlayerSender))
	{
		OutResult = TEXT("ClusteredNodes reroll refused: requester is not authorized.");
		UE_LOG(LogClusteredNodes, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}
	if (!bClusteredNodesInitialized || bGenerateLayoutOnBeginPlay)
	{
		OutResult = TEXT("ClusteredNodes reroll refused: the saved layout is not initialized yet.");
		UE_LOG(LogClusteredNodes, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}
	if (bRerollInProgress)
	{
		OutResult = TEXT("ClusteredNodes reroll refused: another reroll is already executing.");
		UE_LOG(LogClusteredNodes, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}

	constexpr double RerollCooldownSeconds = 10.0;
	const double Now = FPlatformTime::Seconds();
	if (LastRerollAttemptTime.IsSet())
	{
		const double RemainingCooldown = RerollCooldownSeconds - (Now - LastRerollAttemptTime.GetValue());
		if (RemainingCooldown > 0.0)
		{
			OutResult = FString::Printf(TEXT("ClusteredNodes reroll refused: cooldown active (%.1f seconds remaining)."), RemainingCooldown);
			UE_LOG(LogClusteredNodes, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
			return false;
		}
	}

	int32 OccupiedNodeCount = 0;
	int32 RadarTowerCount = 0;
	if (HasRerollSafetyBlockers(OccupiedNodeCount, RadarTowerCount))
	{
		if (RadarTowerCount > 0)
		{
			OutResult = FString::Printf(TEXT("ClusteredNodes reroll refused: %d Radar Tower(s) exist."), RadarTowerCount);
		}
		else if (OccupiedNodeCount > 0)
		{
			OutResult = FString::Printf(TEXT("ClusteredNodes reroll refused: %d randomized resource node(s) are occupied."), OccupiedNodeCount);
		}
		else
		{
			OutResult = TEXT("ClusteredNodes reroll refused: resource-node safety preflight failed.");
		}
		UE_LOG(LogClusteredNodes, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}

	LastRerollAttemptTime = Now;

	ClusteredNodesSubsystemInternal::FScopedBoolReset RerollInProgressGuard(bRerollInProgress);
	ON_SCOPE_EXIT
	{
		ReleasePlanningBuffers();
	};

	const int32 OldSeed = RandomizationSeed;
	const float PreviousDispersionRadius = EffectiveNonClusteredDispersionRadius;
	int32 CandidateSeed = 0;
	if (RequestedSeed.IsSet())
	{
		CandidateSeed = RequestedSeed.GetValue();
	}
	else
	{
		CandidateSeed = static_cast<int32>(FGuid::NewGuid().A);
		while (CandidateSeed == OldSeed)
		{
			CandidateSeed = static_cast<int32>(FGuid::NewGuid().A);
		}
	}
	UE_LOG(LogClusteredNodes, Display,
		TEXT("Reroll beginning: requester=%s oldSeed=%d candidateSeed=%d explicitSeed=%s"),
		*RequesterName, OldSeed, CandidateSeed, RequestedSeed.IsSet() ? TEXT("true") : TEXT("false"));

	CollectResourceNodes();
	const int32 EligibleNodeCount = ClusteredNodes.Num() + NonClusteredNodes.Num();
	BuildPlannedLayout(CandidateSeed);
	if (EligibleNodeCount == 0 || PlannedLayout.Num() != EligibleNodeCount)
	{
		EffectiveNonClusteredDispersionRadius = PreviousDispersionRadius;
		OutResult = TEXT("ClusteredNodes reroll refused: planning or validation failed; no changes were made.");
		UE_LOG(LogClusteredNodes, Error, TEXT("%s requester=%s oldSeed=%d candidateSeed=%d"),
			*OutResult, *RequesterName, OldSeed, CandidateSeed);
		return false;
	}

	if (!RebuildRandomizedNodeIdentitySet())
	{
		EffectiveNonClusteredDispersionRadius = PreviousDispersionRadius;
		OutResult = TEXT("ClusteredNodes reroll refused: randomized node identity preflight failed; no changes were made.");
		UE_LOG(LogClusteredNodes, Error, TEXT("%s requester=%s oldSeed=%d candidateSeed=%d"),
			*OutResult, *RequesterName, OldSeed, CandidateSeed);
		return false;
	}

	FString LinkedDepositSummary;
	if (!ApplyPlannedLayout(&LinkedDepositSummary, false))
	{
		EffectiveNonClusteredDispersionRadius = PreviousDispersionRadius;
		OutResult = TEXT("ClusteredNodes reroll failed during application verification; changes were rolled back and candidate seed was not committed.");
		UE_LOG(LogClusteredNodes, Error, TEXT("%s requester=%s oldSeed=%d candidateSeed=%d"),
			*OutResult, *RequesterName, OldSeed, CandidateSeed);
		return false;
	}

	InvalidateResourceScannerCaches();
	ClearDeferredLinkedDeposits();
	int32 LoadedLinkedDepositCount = 0;
	const int32 DestroyedLinkedDepositCount = DestroyLoadedLinkedDeposits(nullptr, LoadedLinkedDepositCount);
	UE_LOG(LogClusteredNodes, Display,
		TEXT("Linked deposits removed after reroll: loaded=%d destroyed=%d"),
		LoadedLinkedDepositCount, DestroyedLinkedDepositCount);
	LinkedDepositSummary = FString::Printf(
		TEXT("linked deposits removed: loaded=%d destroyed=%d"),
		LoadedLinkedDepositCount, DestroyedLinkedDepositCount);

	RandomizationSeed = CandidateSeed;
	bClusteredNodesInitialized = true;
	bLinkedDepositsRemovedByReroll = true;
	bInitialLinkedDepositSweepCompleted = true;
	RegisterLinkedDepositHandler();
	const FString ResourceSummary = BuildPlannedResourceSummary();
	OutResult = FString::Printf(
		TEXT("ClusteredNodes reroll succeeded: %d -> %d; assignments=%d; %s; %s; final verification succeeded."),
		OldSeed, CandidateSeed, PlannedLayout.Num(), *ResourceSummary, *LinkedDepositSummary);
	UE_LOG(LogClusteredNodes, Display, TEXT("%s requester=%s"), *OutResult, *RequesterName);
	return true;
}
