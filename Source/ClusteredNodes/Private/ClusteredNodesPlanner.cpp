#include "ClusteredNodesPlanner.h"

namespace ClusteredNodesPlannerInternal
{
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
		if (Left.ResourceForm != Right.ResourceForm)
		{
			return static_cast<uint8>(Left.ResourceForm) < static_cast<uint8>(Right.ResourceForm);
		}
		return Left.NodeSoftPath.ToString() < Right.NodeSoftPath.ToString();
	}

	bool IsDestinationLess(const FClusteredNodeData& Left, const FClusteredNodeData& Right)
	{
		if (Left.Location != Right.Location)
		{
			return IsVectorLess(Left.Location, Right.Location);
		}
		if (Left.Rotation != Right.Rotation)
		{
			return IsRotatorLess(Left.Rotation, Right.Rotation);
		}
		return Left.NodeSoftPath.ToString() < Right.NodeSoftPath.ToString();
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
		Assignment.DestinationNodePath = Destination.NodeSoftPath;
		Assignment.ResourceClass = Source.ResourceClass;
		Assignment.DestinationLocation = Destination.Location;
		Assignment.DestinationRotation = Destination.Rotation;
		Assignment.Purity = Source.Purity;
		Assignment.Amount = Source.Amount;
		Assignment.ResourceForm = Source.ResourceForm;
		return Assignment;
	}

	struct FReservationStateKey
	{
		int32 AssignmentIndex = 0;
		TArray<int32, TInlineAllocator<8>> Capacities;

		bool operator==(const FReservationStateKey& Other) const
		{
			return AssignmentIndex == Other.AssignmentIndex && Capacities == Other.Capacities;
		}
	};

	uint32 GetTypeHash(const FReservationStateKey& Key)
	{
		uint32 Hash = ::GetTypeHash(Key.AssignmentIndex);
		for (const int32 Capacity : Key.Capacities)
		{
			Hash = HashCombine(Hash, ::GetTypeHash(Capacity));
		}
		return Hash;
	}

	/**
	 * Builds a seeded weighted permutation of eligible resource indices without replacement,
	 * weighted by each resource's remaining capacity so cluster sites are distributed fairly
	 * in proportion to natural abundance rather than smallest-remainder best-fit.
	 */
	void BuildWeightedCandidateOrder(
		const TArray<int32>& EligibleCandidates,
		const TArray<int32>& RemainingCapacity,
		FRandomStream& RandomStream,
		TArray<int32>& OutOrderedCandidates)
	{
		OutOrderedCandidates.Reset(EligibleCandidates.Num());
		TArray<int32> Pool = EligibleCandidates;
		while (!Pool.IsEmpty())
		{
			int64 TotalWeight = 0;
			for (const int32 ResourceIndex : Pool)
			{
				TotalWeight += FMath::Max(1, RemainingCapacity[ResourceIndex]);
			}

			int64 Pick = static_cast<int64>(RandomStream.RandRange(1, static_cast<int32>(FMath::Min<int64>(TotalWeight, MAX_int32))));
			int32 ChosenPoolIndex = Pool.Num() - 1;
			for (int32 PoolIndex = 0; PoolIndex < Pool.Num(); ++PoolIndex)
			{
				Pick -= FMath::Max(1, RemainingCapacity[Pool[PoolIndex]]);
				if (Pick <= 0)
				{
					ChosenPoolIndex = PoolIndex;
					break;
				}
			}

			OutOrderedCandidates.Add(Pool[ChosenPoolIndex]);
			Pool.RemoveAt(ChosenPoolIndex);
		}
	}

	bool SolveNonClusteredDispersion(
		const TArray<FClusteredNodeData>& Destinations,
		const TArray<int32>& AvailableDestinationIndices,
		const TArray<int32>& InitialResourceCounts,
		const float DispersionRadius,
		const int32 MaxSearchSteps,
		FRandomStream& RandomStream,
		TArray<int32>& OutDestinationResourceAssignments)
	{
		const int32 DestinationCount = AvailableDestinationIndices.Num();
		const int32 ResourceCount = InitialResourceCounts.Num();
		OutDestinationResourceAssignments.Init(INDEX_NONE, DestinationCount);

		if (DestinationCount == 0)
		{
			return true;
		}

		TArray<TArray<int32>> Adjacency;
		Adjacency.SetNum(DestinationCount);
		const double DispersionRadiusSq = FMath::Square(static_cast<double>(DispersionRadius));
		int32 EdgeCount = 0;
		for (int32 LeftIndex = 0; LeftIndex < DestinationCount; ++LeftIndex)
		{
			for (int32 RightIndex = LeftIndex + 1; RightIndex < DestinationCount; ++RightIndex)
			{
				if (FVector::DistSquared(
					Destinations[AvailableDestinationIndices[LeftIndex]].Location,
					Destinations[AvailableDestinationIndices[RightIndex]].Location)
					<= DispersionRadiusSq)
				{
					Adjacency[LeftIndex].Add(RightIndex);
					Adjacency[RightIndex].Add(LeftIndex);
					++EdgeCount;
				}
			}
		}

		// Fast path: when no two singleton destinations fall within DispersionRadius,
		// any seeded shuffle trivially satisfies dispersion with zero graph coloring overhead.
		if (EdgeCount == 0)
		{
			TArray<int32> ResourceBag;
			ResourceBag.Reserve(DestinationCount);
			for (int32 ResourceIndex = 0; ResourceIndex < ResourceCount; ++ResourceIndex)
			{
				for (int32 Count = 0; Count < InitialResourceCounts[ResourceIndex]; ++Count)
				{
					ResourceBag.Add(ResourceIndex);
				}
			}
			if (ResourceBag.Num() != DestinationCount)
			{
				return false;
			}
			ShuffleArray(ResourceBag, RandomStream);
			OutDestinationResourceAssignments = MoveTemp(ResourceBag);
			return true;
		}

		TArray<int32> RemainingResourceCounts = InitialResourceCounts;

		TArray<int32> VertexPriority;
		VertexPriority.Reserve(DestinationCount);
		for (int32 Index = 0; Index < DestinationCount; ++Index)
		{
			VertexPriority.Add(Index);
		}
		ShuffleArray(VertexPriority, RandomStream);
		TArray<int32> VertexRank;
		VertexRank.SetNum(DestinationCount);
		for (int32 Rank = 0; Rank < VertexPriority.Num(); ++Rank)
		{
			VertexRank[VertexPriority[Rank]] = Rank;
		}

		TArray<int32> ResourcePriority;
		ResourcePriority.Reserve(ResourceCount);
		for (int32 Index = 0; Index < ResourceCount; ++Index)
		{
			ResourcePriority.Add(Index);
		}
		ShuffleArray(ResourcePriority, RandomStream);
		TArray<int32> ResourceRank;
		ResourceRank.SetNum(ResourceCount);
		for (int32 Rank = 0; Rank < ResourcePriority.Num(); ++Rank)
		{
			ResourceRank[ResourcePriority[Rank]] = Rank;
		}

		auto CanAssignResource = [&Adjacency, &OutDestinationResourceAssignments](const int32 Vertex, const int32 ResourceIndex)
		{
			for (const int32 Neighbor : Adjacency[Vertex])
			{
				if (OutDestinationResourceAssignments[Neighbor] == ResourceIndex)
				{
					return false;
				}
			}
			return true;
		};

		int32 SearchSteps = 0;
		TFunction<bool(int32)> AssignRecursive;
		AssignRecursive = [&](const int32 AssignedCount)
		{
			if (AssignedCount == DestinationCount)
			{
				return true;
			}

			if (++SearchSteps > MaxSearchSteps)
			{
				return false;
			}

			int32 SelectedVertex = INDEX_NONE;
			int32 FewestOptions = MAX_int32;
			int32 HighestDegree = INDEX_NONE;
			for (int32 Vertex = 0; Vertex < DestinationCount; ++Vertex)
			{
				if (OutDestinationResourceAssignments[Vertex] != INDEX_NONE)
				{
					continue;
				}
				int32 OptionCount = 0;
				for (int32 ResourceIndex = 0; ResourceIndex < ResourceCount; ++ResourceIndex)
				{
					OptionCount += RemainingResourceCounts[ResourceIndex] > 0
						&& CanAssignResource(Vertex, ResourceIndex);
				}
				const int32 Degree = Adjacency[Vertex].Num();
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
			for (int32 ResourceIndex = 0; ResourceIndex < ResourceCount; ++ResourceIndex)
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
				OutDestinationResourceAssignments[SelectedVertex] = ResourceIndex;
				--RemainingResourceCounts[ResourceIndex];

				bool bCapacityValid = true;
				for (int32 CheckResource = 0; CheckResource < ResourceCount && bCapacityValid; ++CheckResource)
				{
					if (RemainingResourceCounts[CheckResource] == 0)
					{
						continue;
					}
					int32 AvailableCapacity = 0;
					for (int32 Vertex = 0; Vertex < DestinationCount; ++Vertex)
					{
						AvailableCapacity += OutDestinationResourceAssignments[Vertex] == INDEX_NONE
							&& CanAssignResource(Vertex, CheckResource);
					}
					bCapacityValid = AvailableCapacity >= RemainingResourceCounts[CheckResource];
				}

				if (bCapacityValid && AssignRecursive(AssignedCount + 1))
				{
					return true;
				}
				++RemainingResourceCounts[ResourceIndex];
				OutDestinationResourceAssignments[SelectedVertex] = INDEX_NONE;
			}
			return false;
		};

		return AssignRecursive(0);
	}
}

bool FClusteredNodesPlanner::IsClusteredResource(const FName ResourceClass)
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

FClusteredNodesPlanResult FClusteredNodesPlanner::BuildPlan(
	const TArray<FClusteredNodeData>& ClusteredNodes,
	const TArray<FClusteredNodeData>& NonClusteredNodes,
	const int32 PlanningSeed,
	const FClusteredNodesPlanSettings& Settings)
{
	using namespace ClusteredNodesPlannerInternal;

	FClusteredNodesPlanResult Result;
	const float ClusterGroupingRadius = FMath::Max(0.0f, Settings.ClusterGroupingRadius);
	const double ClusterGroupingRadiusSq = FMath::Square(static_cast<double>(ClusterGroupingRadius));

	TArray<FClusteredNodeData> Destinations = ClusteredNodes;
	Destinations.Append(NonClusteredNodes);
	if (Destinations.IsEmpty())
	{
		Result.FailureReason = TEXT("no eligible resource nodes supplied to planner");
		return Result;
	}
	Destinations.Sort(IsDestinationLess);

	TArray<FName> ClusteredResourceClasses;
	for (const FClusteredNodeData& Source : ClusteredNodes)
	{
		ClusteredResourceClasses.AddUnique(Source.ResourceClass);
	}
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
						<= ClusterGroupingRadiusSq)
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

	Result.DestinationComponentCount = DestinationComponents.Num();
	Result.MultiNodeComponentCount = MultiNodeComponents.Num();
	Result.ClusterDestinationCount = ClusterDestinationCount;
	Result.SingletonComponentCount = SingletonComponents.Num();

	const int32 RequiredNonClusteredDestinations = NonClusteredNodes.Num();
	if (SingletonComponents.Num() < RequiredNonClusteredDestinations)
	{
		Result.FailureReason = FString::Printf(
			TEXT("cluster-site reservation requires %d non-clustered singleton destinations but only %d are available (clusterSites=%d clusterDestinations=%d)"),
			RequiredNonClusteredDestinations, SingletonComponents.Num(), MultiNodeComponents.Num(), ClusterDestinationCount);
		return Result;
	}

	TArray<int32> ClusteredResourceCounts;
	ClusteredResourceCounts.Reserve(ClusteredResourceClasses.Num());
	for (const FName ResourceClass : ClusteredResourceClasses)
	{
		int32 ResourceCount = 0;
		for (const FClusteredNodeData& Source : SortedClusteredSources)
		{
			ResourceCount += Source.ResourceClass == ResourceClass;
		}
		ClusteredResourceCounts.Add(ResourceCount);
	}

	// Reserve every authored multi-node site for one clustered resource. Components are processed
	// largest-first; each step tries eligible resources in a seeded capacity-weighted order with
	// memoized backtracking fallback so smaller-inventory resources like Oil do not systematically
	// claim the largest sites via smallest-remainder sorting.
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

	TArray<int32> MultiNodeComponentResource;
	MultiNodeComponentResource.Init(INDEX_NONE, MultiNodeComponents.Num());
	TArray<int32> RemainingClusteredCapacity = ClusteredResourceCounts;
	TSet<FReservationStateKey> FailedReservationStates;
	TFunction<bool(int32)> AssignMultiNodeComponents;
	AssignMultiNodeComponents = [&](const int32 AssignmentIndex)
	{
		if (AssignmentIndex == MultiNodeComponents.Num())
		{
			return true;
		}

		FReservationStateKey StateKey;
		StateKey.AssignmentIndex = AssignmentIndex;
		StateKey.Capacities.Append(RemainingClusteredCapacity);
		if (FailedReservationStates.Contains(StateKey))
		{
			return false;
		}

		const int32 ComponentSize = DestinationComponents[MultiNodeComponents[AssignmentIndex]].Num();
		TArray<int32> EligibleCandidates;
		for (int32 ResourceIndex = 0; ResourceIndex < RemainingClusteredCapacity.Num(); ++ResourceIndex)
		{
			if (RemainingClusteredCapacity[ResourceIndex] >= ComponentSize)
			{
				EligibleCandidates.Add(ResourceIndex);
			}
		}

		TArray<int32> OrderedCandidates;
		BuildWeightedCandidateOrder(EligibleCandidates, RemainingClusteredCapacity, RandomStream, OrderedCandidates);

		for (const int32 ResourceIndex : OrderedCandidates)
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
		Result.FailureReason = FString::Printf(
			TEXT("multi-node cluster sites cannot fit within clustered resource inventories clusterSites=%d clusterDestinations=%d"),
			MultiNodeComponents.Num(), ClusterDestinationCount);
		return Result;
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
				Result.FailureReason = TEXT("insufficient singleton capacity while filling clustered resources");
				return Result;
			}
			ClusteredDestinationIndices[ResourceIndex].Append(DestinationComponents[SingletonComponents[NextSingleton++]]);
		}
	}

	Result.PlannedLayout.Reserve(Destinations.Num());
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
			Result.PlannedLayout.Add(MakeAssignment(ResourceSources[Index], Destinations[SelectedDestinationIndices[Index]]));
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
		Result.FailureReason = FString::Printf(
			TEXT("non-clustered inventory mismatch: %d sources, %d destinations"),
			NonClusteredNodes.Num(), AvailableDestinationIndices.Num());
		Result.PlannedLayout.Reset();
		return Result;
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
	Result.NonClusteredDestinationCount = NonClusteredDestinationCount;
	Result.NonClusteredResourceCount = NonClusteredResourceCount;

	TArray<int32> NonClusteredResourceCounts;
	NonClusteredResourceCounts.Init(0, NonClusteredResourceCount);
	for (const FClusteredNodeData& Source : NonClusteredNodes)
	{
		NonClusteredResourceCounts[NonClusteredResourceClasses.IndexOfByKey(Source.ResourceClass)]++;
	}

	// Build progressive dispersion radii from the requested NonClusteredDispersionRadius down to
	// ClusterGroupingRadius (where singletons form an edgeless graph and reduce to a seeded shuffle).
	TArray<float> CandidateDispersionRadii;
	const float TargetDispersionRadius = FMath::Max(Settings.NonClusteredDispersionRadius, ClusterGroupingRadius);
	if (TargetDispersionRadius > ClusterGroupingRadius + KINDA_SMALL_NUMBER)
	{
		static constexpr float ScaleSteps[] = { 1.0f, 0.75f, 0.5f, 0.25f };
		for (const float Scale : ScaleSteps)
		{
			const float CandidateRadius = TargetDispersionRadius * Scale;
			if (CandidateRadius > ClusterGroupingRadius + KINDA_SMALL_NUMBER)
			{
				CandidateDispersionRadii.Add(CandidateRadius);
			}
		}
	}
	CandidateDispersionRadii.Add(ClusterGroupingRadius);

	TArray<int32> DestinationResourceAssignments;
	bool bSolvedDispersion = false;
	float EffectiveDispersionRadius = ClusterGroupingRadius;
	for (const float CandidateRadius : CandidateDispersionRadii)
	{
		if (SolveNonClusteredDispersion(
			Destinations,
			AvailableDestinationIndices,
			NonClusteredResourceCounts,
			CandidateRadius,
			FMath::Max(1, Settings.MaxDispersionSearchSteps),
			RandomStream,
			DestinationResourceAssignments))
		{
			bSolvedDispersion = true;
			EffectiveDispersionRadius = CandidateRadius;
			break;
		}
	}

	if (!bSolvedDispersion)
	{
		Result.FailureReason = FString::Printf(
			TEXT("non-clustered dispersion failed to allocate destinations=%d"),
			NonClusteredDestinationCount);
		Result.PlannedLayout.Reset();
		return Result;
	}
	Result.EffectiveNonClusteredDispersionRadius = EffectiveDispersionRadius;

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
			Result.FailureReason = FString::Printf(
				TEXT("non-clustered dispersion inventory mismatch resource=%s sources=%d destinations=%d"),
				*NonClusteredResourceClasses[ResourceIndex].ToString(), ResourceSources.Num(), ResourceDestinations.Num());
			Result.PlannedLayout.Reset();
			return Result;
		}
		for (int32 Index = 0; Index < ResourceSources.Num(); ++Index)
		{
			Result.PlannedLayout.Add(MakeAssignment(ResourceSources[Index], Destinations[ResourceDestinations[Index]]));
		}
	}

	// Validate cluster exclusion invariant (no differing resource within ClusterGroupingRadius of a clustered node).
	for (int32 LeftIndex = 0; LeftIndex < Result.PlannedLayout.Num(); ++LeftIndex)
	{
		if (!IsClusteredResource(Result.PlannedLayout[LeftIndex].ResourceClass))
		{
			continue;
		}
		for (int32 RightIndex = 0; RightIndex < Result.PlannedLayout.Num(); ++RightIndex)
		{
			if (Result.PlannedLayout[LeftIndex].ResourceClass != Result.PlannedLayout[RightIndex].ResourceClass
				&& FVector::DistSquared(
					Result.PlannedLayout[LeftIndex].DestinationLocation,
					Result.PlannedLayout[RightIndex].DestinationLocation)
					<= ClusterGroupingRadiusSq)
			{
				Result.FailureReason = FString::Printf(
					TEXT("cluster exclusion violated resource=%s location=%s conflictingResource=%s conflictingLocation=%s"),
					*Result.PlannedLayout[LeftIndex].ResourceClass.ToString(),
					*Result.PlannedLayout[LeftIndex].DestinationLocation.ToCompactString(),
					*Result.PlannedLayout[RightIndex].ResourceClass.ToString(),
					*Result.PlannedLayout[RightIndex].DestinationLocation.ToCompactString());
				Result.PlannedLayout.Reset();
				return Result;
			}
		}
	}

	// Validate effective non-clustered same-resource dispersion invariant.
	const double EffectiveDispersionRadiusSq = FMath::Square(static_cast<double>(EffectiveDispersionRadius));
	for (int32 LeftIndex = 0; LeftIndex < Result.PlannedLayout.Num(); ++LeftIndex)
	{
		if (IsClusteredResource(Result.PlannedLayout[LeftIndex].ResourceClass))
		{
			continue;
		}
		for (int32 RightIndex = LeftIndex + 1; RightIndex < Result.PlannedLayout.Num(); ++RightIndex)
		{
			if (Result.PlannedLayout[LeftIndex].ResourceClass == Result.PlannedLayout[RightIndex].ResourceClass
				&& FVector::DistSquared(
					Result.PlannedLayout[LeftIndex].DestinationLocation,
					Result.PlannedLayout[RightIndex].DestinationLocation)
					<= EffectiveDispersionRadiusSq)
			{
				Result.FailureReason = FString::Printf(
					TEXT("non-clustered dispersion violated radius=%.0f resource=%s location=%s conflictingLocation=%s"),
					EffectiveDispersionRadius,
					*Result.PlannedLayout[LeftIndex].ResourceClass.ToString(),
					*Result.PlannedLayout[LeftIndex].DestinationLocation.ToCompactString(),
					*Result.PlannedLayout[RightIndex].DestinationLocation.ToCompactString());
				Result.PlannedLayout.Reset();
				return Result;
			}
		}
	}

	// Validate no non-clustered resource landed inside a multi-node cluster site.
	TSet<FSoftObjectPath> ClusterSitePaths;
	TArray<int32> ClusterSiteIndices;
	for (const int32 ComponentIndex : MultiNodeComponents)
	{
		for (const int32 DestinationIndex : DestinationComponents[ComponentIndex])
		{
			if (!Destinations[DestinationIndex].NodeSoftPath.IsNull())
			{
				ClusterSitePaths.Add(Destinations[DestinationIndex].NodeSoftPath);
			}
			ClusterSiteIndices.Add(DestinationIndex);
		}
	}
	for (const FClusteredNodePlannedAssignment& Assignment : Result.PlannedLayout)
	{
		if (IsClusteredResource(Assignment.ResourceClass))
		{
			continue;
		}
		bool bInsideClusterSite = false;
		if (!Assignment.DestinationNodePath.IsNull() && !ClusterSitePaths.IsEmpty())
		{
			bInsideClusterSite = ClusterSitePaths.Contains(Assignment.DestinationNodePath);
		}
		else
		{
			for (const int32 DestinationIndex : ClusterSiteIndices)
			{
				if (Destinations[DestinationIndex].Location.Equals(Assignment.DestinationLocation, KINDA_SMALL_NUMBER))
				{
					bInsideClusterSite = true;
					break;
				}
			}
		}
		if (bInsideClusterSite)
		{
			Result.FailureReason = FString::Printf(
				TEXT("non-clustered resource=%s assigned inside multi-node cluster site location=%s"),
				*Assignment.ResourceClass.ToString(),
				*Assignment.DestinationLocation.ToCompactString());
			Result.PlannedLayout.Reset();
			return Result;
		}
	}

	Result.bSucceeded = true;
	return Result;
}
