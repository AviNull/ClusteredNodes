#include "ClusteredNodesSubsystem.h"

#include "Buildables/FGBuildableRadarTower.h"
#include "Buildables/FGBuildableResourceExtractorBase.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "TimerManager.h"
#include "FGPlayerController.h"
#include "FGPlayerState.h"
#include "FGPortableMiner.h"
#include "Resources/FGResourceDeposit.h"
#include "UObject/UnrealType.h"

namespace
{
	constexpr float ClusterGroupingRadius = 5000.0f;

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

	bool IsNodeDataLess(const FClusteredNodeData& Left, const FClusteredNodeData& Right)
	{
		const FString LeftResource = Left.ResourceClass.ToString();
		const FString RightResource = Right.ResourceClass.ToString();
		if (LeftResource != RightResource)
		{
			return LeftResource < RightResource;
		}
		if (Left.Location != Right.Location)
		{
			return IsVectorLess(Left.Location, Right.Location);
		}
		if (Left.Rotation != Right.Rotation)
		{
			return IsRotatorLess(Left.Rotation, Right.Rotation);
		}
		if (Left.Purity != Right.Purity)
		{
			return Left.Purity < Right.Purity;
		}
		if (Left.Amount != Right.Amount)
		{
			return Left.Amount < Right.Amount;
		}
		return static_cast<uint8>(Left.ResourceForm) < static_cast<uint8>(Right.ResourceForm);
	}

	bool IsDestinationLess(const FClusteredNodeData& Left, const FClusteredNodeData& Right)
	{
		if (Left.Location != Right.Location)
		{
			return IsVectorLess(Left.Location, Right.Location);
		}
		return IsRotatorLess(Left.Rotation, Right.Rotation);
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
		return static_cast<uint8>(Left.ResourceForm) < static_cast<uint8>(Right.ResourceForm);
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

	template<typename ElementType>
	void ShuffleArray(TArray<ElementType>& Values, FRandomStream& RandomStream)
	{
		for (int32 Index = Values.Num() - 1; Index > 0; --Index)
		{
			const int32 SwapIndex = RandomStream.RandRange(0, Index);
			Values.Swap(Index, SwapIndex);
		}
	}

	FClusteredNodePlannedAssignment MakeAssignment(
		const FClusteredNodeData& Source,
		const FClusteredNodeData& Destination)
	{
		FClusteredNodePlannedAssignment Assignment;
		Assignment.ResourceClass = Source.ResourceClass;
		Assignment.DestinationLocation = Destination.Location;
		Assignment.DestinationRotation = Destination.Rotation;
		Assignment.Purity = Source.Purity;
		Assignment.Amount = Source.Amount;
		Assignment.ResourceForm = Source.ResourceForm;
		return Assignment;
	}

}

AClusteredNodesSubsystem::AClusteredNodesSubsystem()
{
	PrimaryActorTick.bCanEverTick = false;
}

void AClusteredNodesSubsystem::BeginPlay()
{
	Super::BeginPlay();

	if (HasAuthority() && !bSeedStateHandled)
	{
		InitializeSeedState();
	}
	if (HasAuthority() && bSeedStateHandled && bGenerateLayoutOnBeginPlay)
	{
		CollectResourceNodes();
		BuildPlannedLayout(RandomizationSeed);
		if (PlannedLayout.Num() == 459 && ApplyPlannedLayout())
		{
			bClusteredNodesInitialized = true;
			bGenerateLayoutOnBeginPlay = false;
		}
	}
	if (HasAuthority() && bLinkedDepositsRemovedByReroll)
	{
		ActivateLinkedDepositRemoval();
	}
}

void AClusteredNodesSubsystem::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnregisterLinkedDepositRemovalHandler();
	ClearDeferredLinkedDepositRemoval();
	bLinkedDepositRemovalActivated = false;
	RandomizedNodeSoftPaths.Reset();

	// These arrays contain actor-derived state from this world only. Clear them before a map
	// transition so no stale references or planned data survive subsystem teardown.
	ClusteredNodes.Reset();
	NonClusteredNodes.Reset();
	PlannedLayout.Reset();

	Super::EndPlay(EndPlayReason);
}

void AClusteredNodesSubsystem::PostLoadGame_Implementation(const int32 SaveVersion, const int32 GameVersion)
{
	if (HasAuthority())
	{
		InitializeSeedState();
		if (bLinkedDepositsRemovedByReroll)
		{
			ActivateLinkedDepositRemoval();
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
			LogTemp,
			Warning,
			TEXT("ClusteredNodes loaded existing save with seed: %d"),
			RandomizationSeed
		);
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("ClusteredNodes existing randomized layout restored by save; skipping generation and assignment")
		);
		return;
	}

	bSeedStateHandled = true;
	RandomizationSeed = static_cast<int32>(FGuid::NewGuid().A);
	bGenerateLayoutOnBeginPlay = true;
	UE_LOG(
		LogTemp,
		Warning,
		TEXT("ClusteredNodes initialized new save with seed: %d"),
		RandomizationSeed
	);
}

bool AClusteredNodesSubsystem::IsClusteredResource(const FName ResourceClass)
{
	static const TSet<FName> ClusteredResourceClasses =
	{
		FName(TEXT("Desc_OreIron_C")),
		FName(TEXT("Desc_Stone_C")),
		FName(TEXT("Desc_Coal_C")),
		FName(TEXT("Desc_OreCopper_C")),
		FName(TEXT("Desc_LiquidOil_C"))
	};

	return ClusteredResourceClasses.Contains(ResourceClass);
}

bool AClusteredNodesSubsystem::RebuildRandomizedNodeIdentitySet()
{
	constexpr int32 ExpectedNodeCount = 459;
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

	if (RandomizedNodeSoftPaths.Num() != ExpectedNodeCount)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("ClusteredNodes linked-deposit removal deferred: expected %d randomized node identities but found %d"),
			ExpectedNodeCount, RandomizedNodeSoftPaths.Num());
		RandomizedNodeSoftPaths.Reset();
		return false;
	}

	return true;
}

int32 AClusteredNodesSubsystem::DestroyLoadedLinkedDeposits(
	ULevel* Level,
	int32& OutLoadedLinkedDepositCount)
{
	OutLoadedLinkedDepositCount = 0;
	if (!HasAuthority() || RandomizedNodeSoftPaths.Num() != 459)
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
				UE_LOG(LogTemp, Error,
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

void AClusteredNodesSubsystem::RegisterLinkedDepositRemovalHandler()
{
	if (!LinkedDepositLevelAddedHandle.IsValid())
	{
		LinkedDepositLevelAddedHandle = FWorldDelegates::LevelAddedToWorld.AddUObject(
			this, &AClusteredNodesSubsystem::HandleLevelAddedToWorld);
	}
}

void AClusteredNodesSubsystem::UnregisterLinkedDepositRemovalHandler()
{
	if (LinkedDepositLevelAddedHandle.IsValid())
	{
		FWorldDelegates::LevelAddedToWorld.Remove(LinkedDepositLevelAddedHandle);
		LinkedDepositLevelAddedHandle.Reset();
	}
}

void AClusteredNodesSubsystem::ActivateLinkedDepositRemoval()
{
	if (!HasAuthority() || !bLinkedDepositsRemovedByReroll || bLinkedDepositRemovalActivated)
	{
		return;
	}

	bLinkedDepositRemovalActivated = true;
	RegisterLinkedDepositRemovalHandler();
	if (RebuildRandomizedNodeIdentitySet())
	{
		int32 LoadedLinkedDepositCount = 0;
		const int32 DestroyedDepositCount = DestroyLoadedLinkedDeposits(nullptr, LoadedLinkedDepositCount);
		UE_LOG(LogTemp, Warning,
			TEXT("ClusteredNodes linked deposits removed after reroll: loaded=%d destroyed=%d"),
			LoadedLinkedDepositCount, DestroyedDepositCount);
	}
}

void AClusteredNodesSubsystem::HandleLevelAddedToWorld(ULevel* InLevel, UWorld* InWorld)
{
	if (!HasAuthority() || !bLinkedDepositsRemovedByReroll || InWorld != GetWorld() || !InLevel)
	{
		return;
	}

	if (RandomizedNodeSoftPaths.Num() != 459 && !RebuildRandomizedNodeIdentitySet())
	{
		return;
	}

	QueueLinkedDepositsFromStreamingLevel(InLevel);
}

void AClusteredNodesSubsystem::QueueLinkedDepositsFromStreamingLevel(ULevel* Level)
{
	if (!Level || !HasAuthority() || !bLinkedDepositsRemovedByReroll || RandomizedNodeSoftPaths.Num() != 459)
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
			if (!PendingLinkedDepositRemovals.Contains(WeakDeposit))
			{
				PendingLinkedDepositRemovals.Add(WeakDeposit);
				++NewlyQueuedCount;
			}
		}
	}

	if (NewlyQueuedCount == 0)
	{
		return;
	}

	UE_LOG(LogTemp, Warning,
		TEXT("ClusteredNodes linked deposits queued after streaming: queued=%d level=%s"),
		NewlyQueuedCount, *Level->GetOutermost()->GetName());

	if (!bDeferredLinkedDepositRemovalScheduled)
	{
		bDeferredLinkedDepositRemovalScheduled = true;
		DeferredLinkedDepositRemovalTimerHandle = GetWorld()->GetTimerManager().SetTimerForNextTick(
			FTimerDelegate::CreateUObject(this, &AClusteredNodesSubsystem::ProcessDeferredLinkedDepositRemoval));
	}
}

void AClusteredNodesSubsystem::ProcessDeferredLinkedDepositRemoval()
{
	bDeferredLinkedDepositRemovalScheduled = false;
	DeferredLinkedDepositRemovalTimerHandle = FTimerHandle();

	TSet<TWeakObjectPtr<AFGResourceDeposit>> PendingDeposits = MoveTemp(PendingLinkedDepositRemovals);
	PendingLinkedDepositRemovals.Reset();
	if (!HasAuthority() || !bLinkedDepositsRemovedByReroll || RandomizedNodeSoftPaths.Num() != 459)
	{
		return;
	}

	UWorld* const World = GetWorld();
	if (!World)
	{
		return;
	}

	int32 DestroyedDepositCount = 0;
	for (const TWeakObjectPtr<AFGResourceDeposit>& WeakDeposit : PendingDeposits)
	{
		AFGResourceDeposit* Deposit = WeakDeposit.Get();
		if (!IsValid(Deposit) || Deposit->GetWorld() != World)
		{
			continue;
		}

		const FSoftObjectPath LinkedNodePath = Deposit->GetResourceNodeActor().ToSoftObjectPath();
		if (!LinkedNodePath.IsNull() && RandomizedNodeSoftPaths.Contains(LinkedNodePath) && Deposit->Destroy())
		{
			++DestroyedDepositCount;
		}
	}

	if (DestroyedDepositCount > 0)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("ClusteredNodes linked deposits removed after deferred streaming: destroyed=%d"),
			DestroyedDepositCount);
	}
}

void AClusteredNodesSubsystem::ClearDeferredLinkedDepositRemoval()
{
	if (UWorld* World = GetWorld(); World && DeferredLinkedDepositRemovalTimerHandle.IsValid())
	{
		World->GetTimerManager().ClearTimer(DeferredLinkedDepositRemovalTimerHandle);
	}
	DeferredLinkedDepositRemovalTimerHandle = FTimerHandle();
	bDeferredLinkedDepositRemovalScheduled = false;
	PendingLinkedDepositRemovals.Reset();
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
		LogTemp,
		Warning,
		TEXT("ClusteredNodes captured %d clustered nodes and %d non-clustered nodes (%d total)"),
		ClusteredNodes.Num(),
		NonClusteredNodes.Num(),
		ClusteredNodes.Num() + NonClusteredNodes.Num()
	);

}

void AClusteredNodesSubsystem::BuildPlannedLayout(const int32 PlanningSeed)
{
	PlannedLayout.Reset();

	TArray<FClusteredNodeData> Destinations = ClusteredNodes;
	Destinations.Append(NonClusteredNodes);
	Destinations.Sort(IsDestinationLess);

	TArray<FName> ClusteredResourceClasses =
	{
		FName(TEXT("Desc_Coal_C")),
		FName(TEXT("Desc_LiquidOil_C")),
		FName(TEXT("Desc_OreCopper_C")),
		FName(TEXT("Desc_OreIron_C")),
		FName(TEXT("Desc_Stone_C"))
	};
	ClusteredResourceClasses.Sort([](const FName Left, const FName Right)
	{
		return Left.ToString() < Right.ToString();
	});

	FRandomStream RandomStream(PlanningSeed);
	ShuffleArray(ClusteredResourceClasses, RandomStream);

	// A clustered destination claims every destination within the grouping radius. Consequently,
	// every connected component of the radius graph must be owned by one clustered resource or
	// left entirely for the individually-randomized non-clustered pool.
	TArray<TArray<int32>> DestinationComponents;
	TArray<bool> Visited;
	Visited.Init(false, Destinations.Num());
	for (int32 StartIndex = 0; StartIndex < Destinations.Num(); ++StartIndex)
	{
		if (Visited[StartIndex])
		{
			continue;
		}

		TArray<int32>& Component = DestinationComponents.AddDefaulted_GetRef();
		TArray<int32> Pending;
		Pending.Add(StartIndex);
		Visited[StartIndex] = true;
		while (!Pending.IsEmpty())
		{
			const int32 CurrentIndex = Pending.Pop(EAllowShrinking::No);
			Component.Add(CurrentIndex);
			for (int32 CandidateIndex = 0; CandidateIndex < Destinations.Num(); ++CandidateIndex)
			{
				if (!Visited[CandidateIndex]
					&& FVector::DistSquared(Destinations[CurrentIndex].Location, Destinations[CandidateIndex].Location)
						<= FMath::Square(ClusterGroupingRadius))
				{
					Visited[CandidateIndex] = true;
					Pending.Add(CandidateIndex);
				}
			}
		}
		Component.Sort();
	}

	// Canonicalize first, then seed-shuffle to vary which spatial components each save receives.
	DestinationComponents.Sort([&Destinations](const TArray<int32>& Left, const TArray<int32>& Right)
	{
		return IsDestinationLess(Destinations[Left[0]], Destinations[Right[0]]);
	});
	ShuffleArray(DestinationComponents, RandomStream);

	TArray<FClusteredNodeData> SortedClusteredSources = ClusteredNodes;
	SortedClusteredSources.Sort(IsNodeDataLess);

	TArray<int32> MultiNodeComponents;
	TArray<int32> SingletonComponents;
	int32 ClusterDestinationCount = 0;
	for (int32 ComponentIndex = 0; ComponentIndex < DestinationComponents.Num(); ++ComponentIndex)
	{
		if (DestinationComponents[ComponentIndex].Num() >= 2)
		{
			MultiNodeComponents.Add(ComponentIndex);
			ClusterDestinationCount += DestinationComponents[ComponentIndex].Num();
		}
		else
		{
			SingletonComponents.Add(ComponentIndex);
		}
	}

	const int32 RequiredNonClusteredDestinations = NonClusteredNodes.Num();
	if (SingletonComponents.Num() < RequiredNonClusteredDestinations)
	{
		UE_LOG(LogTemp, Error,
			TEXT("ClusteredNodes planning conflict: cluster-site reservation requires %d non-clustered singleton destinations but only %d are available (clusterSites=%d clusterDestinations=%d)"),
			RequiredNonClusteredDestinations, SingletonComponents.Num(), MultiNodeComponents.Num(), ClusterDestinationCount);
		PlannedLayout.Reset();
		return;
	}

	TArray<int32> ClusteredResourceCounts;
	for (const FName ResourceClass : ClusteredResourceClasses)
	{
		int32 ResourceCount = 0;
		for (const FClusteredNodeData& Source : SortedClusteredSources)
		{
			ResourceCount += Source.ResourceClass == ResourceClass;
		}
		ClusteredResourceCounts.Add(ResourceCount);
	}

	// Reserve every authored multi-node site for one common resource. Components are processed
	// largest-first; seeded ranks provide deterministic variety among equal-sized sites/resources.
	TArray<int32> ComponentRank;
	ComponentRank.SetNum(DestinationComponents.Num());
	for (int32 Rank = 0; Rank < DestinationComponents.Num(); ++Rank)
	{
		ComponentRank[Rank] = Rank;
	}
	MultiNodeComponents.Sort([&DestinationComponents, &ComponentRank](const int32 Left, const int32 Right)
	{
		return DestinationComponents[Left].Num() != DestinationComponents[Right].Num()
			? DestinationComponents[Left].Num() > DestinationComponents[Right].Num()
			: ComponentRank[Left] < ComponentRank[Right];
	});

	TArray<int32> ClusteredResourcePriority;
	for (int32 ResourceIndex = 0; ResourceIndex < ClusteredResourceClasses.Num(); ++ResourceIndex)
	{
		ClusteredResourcePriority.Add(ResourceIndex);
	}
	ShuffleArray(ClusteredResourcePriority, RandomStream);
	TArray<int32> ClusteredResourceRank;
	ClusteredResourceRank.SetNum(ClusteredResourceClasses.Num());
	for (int32 Rank = 0; Rank < ClusteredResourcePriority.Num(); ++Rank)
	{
		ClusteredResourceRank[ClusteredResourcePriority[Rank]] = Rank;
	}

	TArray<int32> MultiNodeComponentResource;
	MultiNodeComponentResource.Init(INDEX_NONE, MultiNodeComponents.Num());
	TArray<int32> RemainingClusteredCapacity = ClusteredResourceCounts;
	TSet<FString> FailedReservationStates;
	TFunction<bool(int32)> AssignMultiNodeComponents;
	AssignMultiNodeComponents = [&](const int32 AssignmentIndex)
	{
		if (AssignmentIndex == MultiNodeComponents.Num())
		{
			return true;
		}

		FString StateKey = FString::FromInt(AssignmentIndex);
		for (const int32 Capacity : RemainingClusteredCapacity)
		{
			StateKey += FString::Printf(TEXT(":%d"), Capacity);
		}
		if (FailedReservationStates.Contains(StateKey))
		{
			return false;
		}

		const int32 ComponentSize = DestinationComponents[MultiNodeComponents[AssignmentIndex]].Num();
		TArray<int32> Candidates;
		for (int32 ResourceIndex = 0; ResourceIndex < RemainingClusteredCapacity.Num(); ++ResourceIndex)
		{
			if (RemainingClusteredCapacity[ResourceIndex] >= ComponentSize)
			{
				Candidates.Add(ResourceIndex);
			}
		}
		Candidates.Sort([&RemainingClusteredCapacity, &ClusteredResourceRank, ComponentSize](const int32 Left, const int32 Right)
		{
			const int32 LeftRemainder = RemainingClusteredCapacity[Left] - ComponentSize;
			const int32 RightRemainder = RemainingClusteredCapacity[Right] - ComponentSize;
			return LeftRemainder != RightRemainder
				? LeftRemainder < RightRemainder
				: ClusteredResourceRank[Left] < ClusteredResourceRank[Right];
		});

		for (const int32 ResourceIndex : Candidates)
		{
			MultiNodeComponentResource[AssignmentIndex] = ResourceIndex;
			RemainingClusteredCapacity[ResourceIndex] -= ComponentSize;
			if (AssignMultiNodeComponents(AssignmentIndex + 1))
			{
				return true;
			}
			RemainingClusteredCapacity[ResourceIndex] += ComponentSize;
			MultiNodeComponentResource[AssignmentIndex] = INDEX_NONE;
		}

		FailedReservationStates.Add(MoveTemp(StateKey));
		return false;
	};

	if (!AssignMultiNodeComponents(0))
	{
		UE_LOG(LogTemp, Error,
			TEXT("ClusteredNodes planning conflict: multi-node cluster sites cannot fit within clustered resource inventories clusterSites=%d clusterDestinations=%d"),
			MultiNodeComponents.Num(), ClusterDestinationCount);
		PlannedLayout.Reset();
		return;
	}

	TArray<TArray<int32>> ClusteredDestinationIndices;
	ClusteredDestinationIndices.SetNum(ClusteredResourceClasses.Num());
	for (int32 AssignmentIndex = 0; AssignmentIndex < MultiNodeComponents.Num(); ++AssignmentIndex)
	{
		ClusteredDestinationIndices[MultiNodeComponentResource[AssignmentIndex]].Append(
			DestinationComponents[MultiNodeComponents[AssignmentIndex]]);
	}

	ShuffleArray(SingletonComponents, RandomStream);
	int32 NextSingleton = 0;
	for (int32 ResourceIndex = 0; ResourceIndex < ClusteredResourceClasses.Num(); ++ResourceIndex)
	{
		while (ClusteredDestinationIndices[ResourceIndex].Num() < ClusteredResourceCounts[ResourceIndex])
		{
			if (!SingletonComponents.IsValidIndex(NextSingleton))
			{
				UE_LOG(LogTemp, Error, TEXT("ClusteredNodes planning conflict: insufficient singleton capacity while filling clustered resources"));
				PlannedLayout.Reset();
				return;
			}
			ClusteredDestinationIndices[ResourceIndex].Append(DestinationComponents[SingletonComponents[NextSingleton++]]);
		}
	}

	for (int32 ResourceIndex = 0; ResourceIndex < ClusteredResourceClasses.Num(); ++ResourceIndex)
	{
		const FName ResourceClass = ClusteredResourceClasses[ResourceIndex];
		TArray<FClusteredNodeData> ResourceSources;
		for (const FClusteredNodeData& Source : SortedClusteredSources)
		{
			if (Source.ResourceClass == ResourceClass)
			{
				ResourceSources.Add(Source);
			}
		}
		ShuffleArray(ResourceSources, RandomStream);

		TArray<int32> SelectedDestinationIndices = ClusteredDestinationIndices[ResourceIndex];
		SelectedDestinationIndices.Sort([&Destinations](const int32 Left, const int32 Right)
		{
			return IsDestinationLess(Destinations[Left], Destinations[Right]);
		});
		ShuffleArray(SelectedDestinationIndices, RandomStream);
		for (int32 Index = 0; Index < ResourceSources.Num(); ++Index)
		{
			PlannedLayout.Add(MakeAssignment(ResourceSources[Index], Destinations[SelectedDestinationIndices[Index]]));
		}
	}

	TArray<int32> AvailableDestinationIndices;
	for (; NextSingleton < SingletonComponents.Num(); ++NextSingleton)
	{
		AvailableDestinationIndices.Append(DestinationComponents[SingletonComponents[NextSingleton]]);
	}
	AvailableDestinationIndices.Sort();

	if (NonClusteredNodes.Num() != AvailableDestinationIndices.Num())
	{
		UE_LOG(
			LogTemp,
			Error,
			TEXT("ClusteredNodes planned layout inventory mismatch: %d non-clustered sources, %d destinations"),
			NonClusteredNodes.Num(),
			AvailableDestinationIndices.Num()
		);
		PlannedLayout.Reset();
		return;
	}

	TArray<FName> NonClusteredResourceClasses;
	for (const FClusteredNodeData& Source : NonClusteredNodes)
	{
		NonClusteredResourceClasses.AddUnique(Source.ResourceClass);
	}
	NonClusteredResourceClasses.Sort([](const FName Left, const FName Right)
	{
		return Left.ToString() < Right.ToString();
	});

	const int32 NonClusteredDestinationCount = AvailableDestinationIndices.Num();
	const int32 NonClusteredResourceCount = NonClusteredResourceClasses.Num();
	TArray<TArray<int32>> NonClusteredAdjacency;
	NonClusteredAdjacency.SetNum(NonClusteredDestinationCount);
	for (int32 LeftIndex = 0; LeftIndex < NonClusteredDestinationCount; ++LeftIndex)
	{
		for (int32 RightIndex = LeftIndex + 1; RightIndex < NonClusteredDestinationCount; ++RightIndex)
		{
			if (FVector::DistSquared(
				Destinations[AvailableDestinationIndices[LeftIndex]].Location,
				Destinations[AvailableDestinationIndices[RightIndex]].Location)
				<= FMath::Square(ClusterGroupingRadius))
			{
				NonClusteredAdjacency[LeftIndex].Add(RightIndex);
				NonClusteredAdjacency[RightIndex].Add(LeftIndex);
			}
		}
	}

	TArray<int32> RemainingResourceCounts;
	RemainingResourceCounts.Init(0, NonClusteredResourceCount);
	for (const FClusteredNodeData& Source : NonClusteredNodes)
	{
		RemainingResourceCounts[NonClusteredResourceClasses.IndexOfByKey(Source.ResourceClass)]++;
	}

	TArray<int32> VertexPriority;
	for (int32 Index = 0; Index < NonClusteredDestinationCount; ++Index)
	{
		VertexPriority.Add(Index);
	}
	ShuffleArray(VertexPriority, RandomStream);
	TArray<int32> VertexRank;
	VertexRank.SetNum(NonClusteredDestinationCount);
	for (int32 Rank = 0; Rank < VertexPriority.Num(); ++Rank)
	{
		VertexRank[VertexPriority[Rank]] = Rank;
	}

	TArray<int32> ResourcePriority;
	for (int32 Index = 0; Index < NonClusteredResourceCount; ++Index)
	{
		ResourcePriority.Add(Index);
	}
	ShuffleArray(ResourcePriority, RandomStream);
	TArray<int32> ResourceRank;
	ResourceRank.SetNum(NonClusteredResourceCount);
	for (int32 Rank = 0; Rank < ResourcePriority.Num(); ++Rank)
	{
		ResourceRank[ResourcePriority[Rank]] = Rank;
	}

	TArray<int32> DestinationResourceAssignments;
	DestinationResourceAssignments.Init(INDEX_NONE, NonClusteredDestinationCount);
	auto CanAssignResource = [&NonClusteredAdjacency, &DestinationResourceAssignments](const int32 Vertex, const int32 ResourceIndex)
	{
		for (const int32 Neighbor : NonClusteredAdjacency[Vertex])
		{
			if (DestinationResourceAssignments[Neighbor] == ResourceIndex)
			{
				return false;
			}
		}
		return true;
	};

	TFunction<bool(int32)> AssignNonClusteredResources;
	AssignNonClusteredResources = [&](const int32 AssignedCount)
	{
		if (AssignedCount == NonClusteredDestinationCount)
		{
			return true;
		}

		int32 SelectedVertex = INDEX_NONE;
		int32 FewestOptions = MAX_int32;
		int32 HighestDegree = INDEX_NONE;
		for (int32 Vertex = 0; Vertex < NonClusteredDestinationCount; ++Vertex)
		{
			if (DestinationResourceAssignments[Vertex] != INDEX_NONE)
			{
				continue;
			}
			int32 OptionCount = 0;
			for (int32 ResourceIndex = 0; ResourceIndex < NonClusteredResourceCount; ++ResourceIndex)
			{
				OptionCount += RemainingResourceCounts[ResourceIndex] > 0
					&& CanAssignResource(Vertex, ResourceIndex);
			}
			const int32 Degree = NonClusteredAdjacency[Vertex].Num();
			if (OptionCount < FewestOptions
				|| (OptionCount == FewestOptions && Degree > HighestDegree)
				|| (OptionCount == FewestOptions && Degree == HighestDegree
					&& (SelectedVertex == INDEX_NONE || VertexRank[Vertex] < VertexRank[SelectedVertex])))
			{
				SelectedVertex = Vertex;
				FewestOptions = OptionCount;
				HighestDegree = Degree;
			}
		}

		if (SelectedVertex == INDEX_NONE || FewestOptions == 0)
		{
			return false;
		}

		TArray<int32> CandidateResources;
		for (int32 ResourceIndex = 0; ResourceIndex < NonClusteredResourceCount; ++ResourceIndex)
		{
			if (RemainingResourceCounts[ResourceIndex] > 0 && CanAssignResource(SelectedVertex, ResourceIndex))
			{
				CandidateResources.Add(ResourceIndex);
			}
		}
		CandidateResources.Sort([&RemainingResourceCounts, &ResourceRank](const int32 Left, const int32 Right)
		{
			return RemainingResourceCounts[Left] != RemainingResourceCounts[Right]
				? RemainingResourceCounts[Left] > RemainingResourceCounts[Right]
				: ResourceRank[Left] < ResourceRank[Right];
		});

		for (const int32 ResourceIndex : CandidateResources)
		{
			DestinationResourceAssignments[SelectedVertex] = ResourceIndex;
			--RemainingResourceCounts[ResourceIndex];

			bool bCapacityValid = true;
			for (int32 CheckResource = 0; CheckResource < NonClusteredResourceCount && bCapacityValid; ++CheckResource)
			{
				int32 AvailableCapacity = 0;
				for (int32 Vertex = 0; Vertex < NonClusteredDestinationCount; ++Vertex)
				{
					AvailableCapacity += DestinationResourceAssignments[Vertex] == INDEX_NONE
						&& CanAssignResource(Vertex, CheckResource);
				}
				bCapacityValid = AvailableCapacity >= RemainingResourceCounts[CheckResource];
			}

			if (bCapacityValid && AssignNonClusteredResources(AssignedCount + 1))
			{
				return true;
			}
			++RemainingResourceCounts[ResourceIndex];
			DestinationResourceAssignments[SelectedVertex] = INDEX_NONE;
		}
		return false;
	};

	if (!AssignNonClusteredResources(0))
	{
		UE_LOG(LogTemp, Error,
			TEXT("ClusteredNodes planning conflict: 50m same-resource dispersion cannot allocate all non-clustered resources destinations=%d"),
			NonClusteredDestinationCount);
		PlannedLayout.Reset();
		return;
	}

	for (int32 ResourceIndex = 0; ResourceIndex < NonClusteredResourceCount; ++ResourceIndex)
	{
		TArray<FClusteredNodeData> ResourceSources;
		TArray<int32> ResourceDestinations;
		for (const FClusteredNodeData& Source : NonClusteredNodes)
		{
			if (Source.ResourceClass == NonClusteredResourceClasses[ResourceIndex])
			{
				ResourceSources.Add(Source);
			}
		}
		ResourceSources.Sort(IsNodeDataLess);
		ShuffleArray(ResourceSources, RandomStream);
		for (int32 Vertex = 0; Vertex < NonClusteredDestinationCount; ++Vertex)
		{
			if (DestinationResourceAssignments[Vertex] == ResourceIndex)
			{
				ResourceDestinations.Add(AvailableDestinationIndices[Vertex]);
			}
		}
		ResourceDestinations.Sort([&Destinations](const int32 Left, const int32 Right)
		{
			return IsDestinationLess(Destinations[Left], Destinations[Right]);
		});
		ShuffleArray(ResourceDestinations, RandomStream);
		if (ResourceSources.Num() != ResourceDestinations.Num())
		{
			UE_LOG(LogTemp, Error,
				TEXT("ClusteredNodes planning conflict: non-clustered dispersion inventory mismatch resource=%s sources=%d destinations=%d"),
				*NonClusteredResourceClasses[ResourceIndex].ToString(), ResourceSources.Num(), ResourceDestinations.Num());
			PlannedLayout.Reset();
			return;
		}
		for (int32 Index = 0; Index < ResourceSources.Num(); ++Index)
		{
			PlannedLayout.Add(MakeAssignment(ResourceSources[Index], Destinations[ResourceDestinations[Index]]));
		}
	}

	for (int32 LeftIndex = 0; LeftIndex < PlannedLayout.Num(); ++LeftIndex)
	{
		if (!IsClusteredResource(PlannedLayout[LeftIndex].ResourceClass))
		{
			continue;
		}
		for (int32 RightIndex = 0; RightIndex < PlannedLayout.Num(); ++RightIndex)
		{
			if (PlannedLayout[LeftIndex].ResourceClass != PlannedLayout[RightIndex].ResourceClass
				&& FVector::DistSquared(PlannedLayout[LeftIndex].DestinationLocation, PlannedLayout[RightIndex].DestinationLocation)
					<= FMath::Square(ClusterGroupingRadius))
			{
				UE_LOG(LogTemp, Error,
					TEXT("ClusteredNodes planning conflict: exclusion violated resource=%s location=%s conflictingResource=%s conflictingLocation=%s"),
					*PlannedLayout[LeftIndex].ResourceClass.ToString(), *PlannedLayout[LeftIndex].DestinationLocation.ToCompactString(),
					*PlannedLayout[RightIndex].ResourceClass.ToString(), *PlannedLayout[RightIndex].DestinationLocation.ToCompactString());
				PlannedLayout.Reset();
				return;
			}
		}
	}

	for (int32 LeftIndex = 0; LeftIndex < PlannedLayout.Num(); ++LeftIndex)
	{
		if (IsClusteredResource(PlannedLayout[LeftIndex].ResourceClass))
		{
			continue;
		}
		for (int32 RightIndex = LeftIndex + 1; RightIndex < PlannedLayout.Num(); ++RightIndex)
		{
			if (PlannedLayout[LeftIndex].ResourceClass == PlannedLayout[RightIndex].ResourceClass
				&& FVector::DistSquared(PlannedLayout[LeftIndex].DestinationLocation, PlannedLayout[RightIndex].DestinationLocation)
					<= FMath::Square(ClusterGroupingRadius))
			{
				UE_LOG(LogTemp, Error,
					TEXT("ClusteredNodes planning conflict: non-clustered dispersion violated resource=%s location=%s conflictingLocation=%s"),
					*PlannedLayout[LeftIndex].ResourceClass.ToString(),
					*PlannedLayout[LeftIndex].DestinationLocation.ToCompactString(),
					*PlannedLayout[RightIndex].DestinationLocation.ToCompactString());
				PlannedLayout.Reset();
				return;
			}
		}
	}

	TSet<int32> ClusterSiteDestinationIndices;
	for (const int32 ComponentIndex : MultiNodeComponents)
	{
		for (const int32 DestinationIndex : DestinationComponents[ComponentIndex])
		{
			ClusterSiteDestinationIndices.Add(DestinationIndex);
		}
	}
	int32 RareAssignmentsInClusterSites = 0;
	for (const FClusteredNodePlannedAssignment& Assignment : PlannedLayout)
	{
		if (IsClusteredResource(Assignment.ResourceClass))
		{
			continue;
		}
		for (const int32 DestinationIndex : ClusterSiteDestinationIndices)
		{
			if (Destinations[DestinationIndex].Location.Equals(Assignment.DestinationLocation, KINDA_SMALL_NUMBER))
			{
				++RareAssignmentsInClusterSites;
				UE_LOG(LogTemp, Error,
					TEXT("ClusteredNodes planning conflict: non-clustered resource=%s assigned inside multi-node cluster site location=%s"),
					*Assignment.ResourceClass.ToString(), *Assignment.DestinationLocation.ToCompactString());
				break;
			}
		}
	}
	if (RareAssignmentsInClusterSites != 0)
	{
		PlannedLayout.Reset();
		return;
	}

	UE_LOG(LogTemp, Warning,
		TEXT("ClusteredNodes cluster exclusion validated: radius=5000 components=%d assignments=%d"),
		DestinationComponents.Num(), PlannedLayout.Num());
	UE_LOG(LogTemp, Warning,
		TEXT("ClusteredNodes non-clustered dispersion validated: radius=5000 resources=%d assignments=%d"),
		NonClusteredResourceCount, NonClusteredDestinationCount);
	UE_LOG(LogTemp, Warning,
		TEXT("ClusteredNodes cluster-site reservation validated: clusterSites=%d clusterDestinations=%d singletonDestinations=%d rareAssignmentsInClusterSites=%d"),
		MultiNodeComponents.Num(), ClusterDestinationCount, SingletonComponents.Num(), RareAssignmentsInClusterSites);

}

bool AClusteredNodesSubsystem::ApplyPlannedLayout(
	FString* OutLinkedDepositSummary,
	const bool bUpdateLinkedDeposits)
{
	if (!HasAuthority())
	{
		return false;
	}

	constexpr int32 ExpectedNodeCount = 459;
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
		return IsResourceNodeActorLess(Left, Right);
	});

	if (PlannedLayout.Num() != ExpectedNodeCount || EligibleActors.Num() != ExpectedNodeCount)
	{
		UE_LOG(LogTemp, Error,
			TEXT("ClusteredNodes assignment aborted: expected=459 nodes=%d assignments=%d"),
			EligibleActors.Num(), PlannedLayout.Num());
		return false;
	}

	TMap<FName, TSubclassOf<UFGResourceDescriptor>> ResourceClasses;
	TMap<FString, int32> BaselinePurityCounts;
	auto MakeResourcePurityKey = [](const FName ResourceClass, const EResourcePurity Purity)
	{
		return FString::Printf(TEXT("%s|%u"), *ResourceClass.ToString(), static_cast<uint8>(Purity));
	};
	for (AFGResourceNode* Actor : EligibleActors)
	{
		ResourceClasses.FindOrAdd(Actor->GetResourceClass()->GetFName()) = Actor->GetResourceClass();
		BaselinePurityCounts.FindOrAdd(MakeResourcePurityKey(
			Actor->GetResourceClass()->GetFName(), Actor->GetResourcePurity()))++;
	}

	TArray<FClusteredNodePlannedAssignment> SortedAssignments = PlannedLayout;
	SortedAssignments.Sort(IsPlannedAssignmentLess);
	for (int32 AssignmentIndex = 1; AssignmentIndex < SortedAssignments.Num(); ++AssignmentIndex)
	{
		const FClusteredNodePlannedAssignment& Previous = SortedAssignments[AssignmentIndex - 1];
		const FClusteredNodePlannedAssignment& Current = SortedAssignments[AssignmentIndex];
		if (Previous.DestinationLocation.Equals(Current.DestinationLocation, LocationTolerance)
			&& Previous.DestinationRotation.Equals(Current.DestinationRotation, RotationTolerance))
		{
			UE_LOG(LogTemp, Error,
				TEXT("ClusteredNodes assignment aborted: duplicate destination location=%s rotation=%s"),
				*Current.DestinationLocation.ToCompactString(), *Current.DestinationRotation.ToCompactString());
			return false;
		}
	}
	struct FValidatedAssignment
	{
		AFGResourceNode* DestinationNode = nullptr;
		TSubclassOf<UFGResourceDescriptor> PlannedResourceClass;
		FClusteredNodePlannedAssignment Assignment;
		FTransform AuthoredTransform;
	};

	TSet<AFGResourceNode*> UsedDestinationNodes;
	TArray<FValidatedAssignment> ValidatedAssignments;
	ValidatedAssignments.Reserve(ExpectedNodeCount);

	for (const FClusteredNodePlannedAssignment& Assignment : SortedAssignments)
	{
		const TSubclassOf<UFGResourceDescriptor>* PlannedResourceClass = ResourceClasses.Find(Assignment.ResourceClass);
		if (!PlannedResourceClass || !*PlannedResourceClass
			|| !(*PlannedResourceClass)->IsChildOf(UFGResourceDescriptor::StaticClass()))
		{
			UE_LOG(LogTemp, Error,
				TEXT("ClusteredNodes assignment aborted: unresolved resource class=%s destination=%s"),
				*Assignment.ResourceClass.ToString(), *Assignment.DestinationLocation.ToCompactString());
			return false;
		}

		AFGResourceNode* DestinationNode = nullptr;
		for (AFGResourceNode* Candidate : EligibleActors)
		{
			if (!UsedDestinationNodes.Contains(Candidate)
				&& Candidate->GetActorLocation().Equals(Assignment.DestinationLocation, LocationTolerance)
				&& Candidate->GetActorRotation().Equals(Assignment.DestinationRotation, RotationTolerance))
			{
				if (DestinationNode)
				{
					UE_LOG(LogTemp, Error,
						TEXT("ClusteredNodes assignment aborted: destination maps to multiple nodes location=%s rotation=%s"),
						*Assignment.DestinationLocation.ToCompactString(), *Assignment.DestinationRotation.ToCompactString());
					return false;
				}
				DestinationNode = Candidate;
			}
		}

		if (!DestinationNode)
		{
			UE_LOG(LogTemp, Error,
				TEXT("ClusteredNodes assignment aborted: no node at destination=%s rotation=%s resource=%s purity=%d"),
				*Assignment.DestinationLocation.ToCompactString(), *Assignment.DestinationRotation.ToCompactString(),
				*Assignment.ResourceClass.ToString(), static_cast<uint8>(Assignment.Purity.GetValue()));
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
		UE_LOG(LogTemp, Error,
			TEXT("ClusteredNodes assignment aborted: incomplete destination mapping nodes=%d assignments=%d"),
			UsedDestinationNodes.Num(), ValidatedAssignments.Num());
		return false;
	}

	// All mutation paths below are void APIs. Verify their required local visual/replication hooks
	// before changing the first node so a missing hook cannot create a partially applied layout.
	for (const FValidatedAssignment& Validated : ValidatedAssignments)
	{
		if (!Validated.DestinationNode->FindFunction(TEXT("OnRep_ResourceClassOverride")))
		{
			UE_LOG(LogTemp, Error,
				TEXT("ClusteredNodes assignment aborted: node=%s is missing OnRep_ResourceClassOverride"),
				*Validated.DestinationNode->GetPathName());
			return false;
		}

		if (bUpdateLinkedDeposits)
		{
			TArray<AFGResourceDeposit*> NodeDeposits;
			LinkedDepositsByNode.MultiFind(Validated.DestinationNode, NodeDeposits);
			for (AFGResourceDeposit* Deposit : NodeDeposits)
			{
				if (!IsValid(Deposit)
					|| !Deposit->FindFunction(TEXT("OnRep_ResourceDepositTableIndex"))
					|| !Deposit->FindFunction(TEXT("OnRep_ResourceClassOverride")))
				{
					UE_LOG(LogTemp, Error,
						TEXT("ClusteredNodes assignment aborted: linked deposit=%s node=%s lacks a required refresh path"),
						Deposit ? *Deposit->GetPathName() : TEXT("null"),
						*Validated.DestinationNode->GetPathName());
					return false;
				}
			}
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("ClusteredNodes assignment validated: nodes=459 assignments=459"));

	int32 SuccessfulAssignments = 0;
	int32 FailedAssignments = 0;
	int32 LocalResourceRepNotifyFailures = 0;
	int32 LinkedDepositCount = 0;
	int32 LinkedDepositsResourceUpdated = 0;
	int32 LinkedDepositFailures = 0;
	TMap<FName, int32> AppliedCountsByResource;
	const FIntProperty* ResourcesLeftProperty = bUpdateLinkedDeposits
		? FindFProperty<FIntProperty>(AFGResourceNode::StaticClass(), TEXT("mResourcesLeft"))
		: nullptr;
	const FBoolProperty* DepositEmptiedProperty = bUpdateLinkedDeposits
		? FindFProperty<FBoolProperty>(AFGResourceDeposit::StaticClass(), TEXT("mIsEmptied"))
		: nullptr;

	for (FValidatedAssignment& Validated : ValidatedAssignments)
	{
		AFGResourceNode* DestinationNode = Validated.DestinationNode;
		DestinationNode->SetResourceClassOverride(Validated.PlannedResourceClass);
		DestinationNode->SetResourcePurityOverride(Validated.Assignment.Purity.GetValue());
		UFunction* ResourceClassRepNotify = DestinationNode->FindFunction(TEXT("OnRep_ResourceClassOverride"));
		if (ResourceClassRepNotify)
		{
			DestinationNode->ProcessEvent(ResourceClassRepNotify, nullptr);
		}
		else
		{
			++LocalResourceRepNotifyFailures;
			UE_LOG(LogTemp, Error,
				TEXT("ClusteredNodes local resource RepNotify failed: node=%s class=%s resource=%s reason=function not found"),
				*DestinationNode->GetPathName(), *DestinationNode->GetClass()->GetPathName(),
				*Validated.Assignment.ResourceClass.ToString());
		}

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
			UE_LOG(LogTemp, Error,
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
			for (AFGResourceDeposit* Deposit : NodeDeposits)
			{
				++LinkedDepositCount;
				const FName OriginalDepositResource = Deposit->GetResourceClass()
					? Deposit->GetResourceClass()->GetFName()
					: NAME_None;
				const int32 ResourcesLeft = ResourcesLeftProperty
					? ResourcesLeftProperty->GetPropertyValue_InContainer(Deposit)
					: 0;
				const bool bWasEmptied = DepositEmptiedProperty
					? DepositEmptiedProperty->GetPropertyValue_InContainer(Deposit)
					: Deposit->IsDepositEmpty();

				Deposit->SetOverrideResourceClass(Validated.PlannedResourceClass);
				Deposit->TrySetDesiredResourceType(Validated.PlannedResourceClass);
				Deposit->SetupResourceInfo();
				Deposit->SetResourceClassOverride(Validated.PlannedResourceClass);

				bool bDepositRefreshSucceeded = true;
				if (UFunction* DepositTableRepNotify = Deposit->FindFunction(TEXT("OnRep_ResourceDepositTableIndex")))
				{
					Deposit->ProcessEvent(DepositTableRepNotify, nullptr);
				}
				else
				{
					bDepositRefreshSucceeded = false;
				}
				if (UFunction* DepositResourceRepNotify = Deposit->FindFunction(TEXT("OnRep_ResourceClassOverride")))
				{
					Deposit->ProcessEvent(DepositResourceRepNotify, nullptr);
				}
				else
				{
					bDepositRefreshSucceeded = false;
				}
				if (ResourcesLeftProperty)
				{
					ResourcesLeftProperty->SetPropertyValue_InContainer(Deposit, ResourcesLeft);
				}
				if (DepositEmptiedProperty)
				{
					DepositEmptiedProperty->SetPropertyValue_InContainer(Deposit, bWasEmptied);
				}
				if (bWasEmptied)
				{
					Deposit->PlayDepletedEffect(Validated.PlannedResourceClass);
				}

				if (Deposit->GetResourceClass() == Validated.PlannedResourceClass && bDepositRefreshSucceeded)
				{
					++LinkedDepositsResourceUpdated;
				}
				else
				{
					++LinkedDepositFailures;
					UE_LOG(LogTemp, Error,
						TEXT("ClusteredNodes linked deposit update failed: deposit=%s node=%s originalResource=%s desiredResource=%s effectiveResource=%s mResourcesLeft=%d mIsEmptied=%s refresh=%s"),
						*Deposit->GetPathName(), *DestinationNode->GetPathName(),
						*OriginalDepositResource.ToString(),
						*Validated.Assignment.ResourceClass.ToString(),
						Deposit->GetResourceClass() ? *Deposit->GetResourceClass()->GetName() : TEXT("null"),
						ResourcesLeftProperty ? ResourcesLeftProperty->GetPropertyValue_InContainer(Deposit) : ResourcesLeft,
						Deposit->IsDepositEmpty() ? TEXT("true") : TEXT("false"),
						bDepositRefreshSucceeded ? TEXT("valid") : TEXT("missing RepNotify"));
				}
			}
		}
	}

	if (bUpdateLinkedDeposits)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("ClusteredNodes linked deposits updated: linked=%d moved=0 resourceUpdated=%d failed=%d"),
			LinkedDepositCount, LinkedDepositsResourceUpdated, LinkedDepositFailures);
		if (OutLinkedDepositSummary)
		{
			*OutLinkedDepositSummary = FString::Printf(
				TEXT("linked deposits=%d updated=%d failed=%d"),
				LinkedDepositCount, LinkedDepositsResourceUpdated, LinkedDepositFailures);
		}
	}
	else if (OutLinkedDepositSummary)
	{
		*OutLinkedDepositSummary = TEXT("linked deposits pending post-success removal");
	}
	UE_LOG(LogTemp, Warning, TEXT("ClusteredNodes assignment applied: nodes=%d failed=%d"),
		SuccessfulAssignments, FailedAssignments);

	TArray<FName> AppliedResourceClasses;
	AppliedCountsByResource.GetKeys(AppliedResourceClasses);
	AppliedResourceClasses.Sort([](const FName Left, const FName Right)
	{
		return Left.ToString() < Right.ToString();
	});
	for (const FName ResourceClass : AppliedResourceClasses)
	{
		UE_LOG(LogTemp, Warning, TEXT("ClusteredNodes assignment resource: resource=%s count=%d"),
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
			UE_LOG(LogTemp, Error,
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
		UE_LOG(LogTemp, Warning, TEXT("ClusteredNodes assignment verification succeeded"));
		return true;
	}
	else
	{
		UE_LOG(LogTemp, Error,
			TEXT("ClusteredNodes assignment verification failed: nodes=%d assignments=%s authoredTransforms=%s resourcePurityCounts=%s untouchedNodeTypes=%s applied=%d failed=%d repNotifyFailures=%d depositFailures=%d"),
			ActorsAfterAssignment.Num(), bAssignmentsMatch ? TEXT("valid") : TEXT("invalid"),
			bAuthoredTransformsPreserved ? TEXT("valid") : TEXT("invalid"),
			bCountsMatch ? TEXT("valid") : TEXT("invalid"),
			bUntouchedNodesPreserved ? TEXT("valid") : TEXT("invalid"),
			SuccessfulAssignments, FailedAssignments, LocalResourceRepNotifyFailures, LinkedDepositFailures);
	}
	return false;
}

bool AClusteredNodesSubsystem::IsRerollRequesterAuthorized(AFGPlayerController* RequestingPlayer) const
{
	if (!RequestingPlayer)
	{
		return false;
	}

	// Standalone has exactly one local player. Networked sessions require the game's replicated
	// native server-admin state; no mod-specific administrator list is maintained.
	if (GetNetMode() == NM_Standalone)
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
	for (TActorIterator<AFGResourceNode> It(GetWorld()); It; ++It)
	{
		const AFGResourceNode* ResourceNode = *It;
		if (ResourceNode
			&& ResourceNode->GetResourceNodeType() == EResourceNodeType::Node
			&& ResourceNode->GetResourceClass())
		{
			RandomizedDestinationNodes.Add(ResourceNode);
		}
	}

	constexpr int32 ExpectedNodeCount = 459;
	if (RandomizedDestinationNodes.Num() != ExpectedNodeCount)
	{
		UE_LOG(LogTemp, Error,
			TEXT("ClusteredNodes reroll safety preflight failed: expected %d normal destinations but found %d"),
			ExpectedNodeCount, RandomizedDestinationNodes.Num());
		return true;
	}

	TSet<const AFGResourceNode*> OccupiedNodes;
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

bool AClusteredNodesSubsystem::ExecuteManualReroll(
	AFGPlayerController* RequestingPlayer,
	const FString& RequesterName,
	FString& OutResult)
{
	if (!HasAuthority())
	{
		OutResult = TEXT("ClusteredNodes reroll refused: command must execute on the server.");
		UE_LOG(LogTemp, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}
	if (!IsRerollRequesterAuthorized(RequestingPlayer))
	{
		OutResult = TEXT("ClusteredNodes reroll refused: requester is not authorized.");
		UE_LOG(LogTemp, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}
	if (!bClusteredNodesInitialized || bGenerateLayoutOnBeginPlay)
	{
		OutResult = TEXT("ClusteredNodes reroll refused: the saved layout is not initialized yet.");
		UE_LOG(LogTemp, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}
	if (bRerollInProgress)
	{
		OutResult = TEXT("ClusteredNodes reroll refused: another reroll is already executing.");
		UE_LOG(LogTemp, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}

	constexpr double RerollCooldownSeconds = 10.0;
	const double Now = FPlatformTime::Seconds();
	const double RemainingCooldown = RerollCooldownSeconds - (Now - LastRerollAttemptTime);
	if (RemainingCooldown > 0.0)
	{
		OutResult = FString::Printf(TEXT("ClusteredNodes reroll refused: cooldown active (%.1f seconds remaining)."), RemainingCooldown);
		UE_LOG(LogTemp, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}
	LastRerollAttemptTime = Now;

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
		UE_LOG(LogTemp, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
		return false;
	}

	FScopedBoolReset RerollInProgressGuard(bRerollInProgress);
	const int32 OldSeed = RandomizationSeed;
	int32 CandidateSeed = static_cast<int32>(FGuid::NewGuid().A);
	while (CandidateSeed == OldSeed)
	{
		CandidateSeed = static_cast<int32>(FGuid::NewGuid().A);
	}
	UE_LOG(LogTemp, Warning,
		TEXT("ClusteredNodes reroll beginning: requester=%s oldSeed=%d candidateSeed=%d"),
		*RequesterName, OldSeed, CandidateSeed);

	CollectResourceNodes();
	BuildPlannedLayout(CandidateSeed);
	if (PlannedLayout.Num() != 459)
	{
		OutResult = TEXT("ClusteredNodes reroll refused: planning or validation failed; no changes were made.");
		UE_LOG(LogTemp, Error, TEXT("%s requester=%s oldSeed=%d candidateSeed=%d"),
			*OutResult, *RequesterName, OldSeed, CandidateSeed);
		return false;
	}

	if (!RebuildRandomizedNodeIdentitySet())
	{
		OutResult = TEXT("ClusteredNodes reroll refused: randomized node identity preflight failed; no changes were made.");
		UE_LOG(LogTemp, Error, TEXT("%s requester=%s oldSeed=%d candidateSeed=%d"),
			*OutResult, *RequesterName, OldSeed, CandidateSeed);
		return false;
	}

	FString LinkedDepositSummary;
	if (!ApplyPlannedLayout(&LinkedDepositSummary, false))
	{
		OutResult = TEXT("ClusteredNodes reroll failed during application verification; candidate seed was not committed.");
		UE_LOG(LogTemp, Error, TEXT("%s requester=%s oldSeed=%d candidateSeed=%d"),
			*OutResult, *RequesterName, OldSeed, CandidateSeed);
		return false;
	}

	int32 LoadedLinkedDepositCount = 0;
	const int32 DestroyedLinkedDepositCount = DestroyLoadedLinkedDeposits(nullptr, LoadedLinkedDepositCount);
	UE_LOG(LogTemp, Warning,
		TEXT("ClusteredNodes linked deposits removed after reroll: loaded=%d destroyed=%d"),
		LoadedLinkedDepositCount, DestroyedLinkedDepositCount);
	LinkedDepositSummary = FString::Printf(
		TEXT("linked deposits removed: loaded=%d destroyed=%d"),
		LoadedLinkedDepositCount, DestroyedLinkedDepositCount);

	RandomizationSeed = CandidateSeed;
	bClusteredNodesInitialized = true;
	bLinkedDepositsRemovedByReroll = true;
	RegisterLinkedDepositRemovalHandler();
	const FString ResourceSummary = BuildPlannedResourceSummary();
	OutResult = FString::Printf(
		TEXT("ClusteredNodes reroll succeeded: %d -> %d; assignments=%d; %s; %s; final verification succeeded."),
		OldSeed, CandidateSeed, PlannedLayout.Num(), *ResourceSummary, *LinkedDepositSummary);
	UE_LOG(LogTemp, Warning, TEXT("%s requester=%s"), *OutResult, *RequesterName);
	return true;
}
