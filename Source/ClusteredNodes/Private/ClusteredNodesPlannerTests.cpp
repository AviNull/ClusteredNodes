#include "ClusteredNodesPlanner.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace ClusteredNodesPlannerTestsInternal
{
	FClusteredNodeData MakeTestNode(
		const int32 Index,
		const FName ResourceClass,
		const FVector& Location,
		const EResourcePurity Purity = EResourcePurity::RP_Normal)
	{
		FClusteredNodeData Node;
		Node.NodeSoftPath = FSoftObjectPath(FString::Printf(TEXT("/Game/Test/Map.Map:PersistentLevel.Node_%d"), Index));
		Node.ResourceClass = ResourceClass;
		Node.Location = Location;
		Node.Rotation = FRotator::ZeroRotator;
		Node.Purity = Purity;
		Node.Amount = EResourceAmount::RA_Infinite;
		Node.ResourceForm = (ResourceClass == FName(TEXT("Desc_LiquidOil_C")))
			? EResourceForm::RF_LIQUID
			: EResourceForm::RF_SOLID;
		return Node;
	}

	/**
	 * Builds a synthetic world approximating Satisfactory's cluster geometry:
	 * multi-node sites of sizes 6, 5, 4, 3, 2 (spaced 15 m within each site, 1 km between sites)
	 * plus singleton sites arranged in pairs 150 m apart (outside 50 m cluster radius,
	 * inside 300 m non-clustered dispersion radius).
	 */
	void BuildSyntheticMap(
		TArray<FClusteredNodeData>& OutClusteredNodes,
		TArray<FClusteredNodeData>& OutNonClusteredNodes)
	{
		OutClusteredNodes.Reset();
		OutNonClusteredNodes.Reset();

		TArray<FVector> Locations;
		int32 SiteId = 0;
		auto AddClusterSite = [&Locations, &SiteId](const int32 NodeCount)
		{
			const FVector Base(static_cast<double>(SiteId % 10) * 100000.0, static_cast<double>(SiteId / 10) * 100000.0, 0.0);
			++SiteId;
			for (int32 i = 0; i < NodeCount; ++i)
			{
				Locations.Add(Base + FVector(static_cast<double>(i) * 1500.0, 0.0, 0.0));
			}
		};

		// Multi-node cluster sites (total = 6 + 5 + 4*3 + 3*6 + 2*12 = 65 nodes in clusters).
		AddClusterSite(6);
		AddClusterSite(5);
		for (int32 i = 0; i < 3; ++i) { AddClusterSite(4); }
		for (int32 i = 0; i < 6; ++i) { AddClusterSite(3); }
		for (int32 i = 0; i < 12; ++i) { AddClusterSite(2); }

		// Singleton sites arranged in pairs 150 m apart (15,000 cm), well outside 50 m cluster
		// radius but well inside the 300 m non-clustered dispersion radius (total = 60 singletons).
		for (int32 PairIndex = 0; PairIndex < 30; ++PairIndex)
		{
			const FVector PairBase(
				static_cast<double>(PairIndex % 6) * 100000.0,
				500000.0 + static_cast<double>(PairIndex / 6) * 100000.0,
				0.0);
			Locations.Add(PairBase);
			Locations.Add(PairBase + FVector(15000.0, 0.0, 0.0));
		}

		// Populate clustered resources (total = 85: Iron 34, Limestone 22, Coal 13, Copper 10, Oil 6).
		struct FResourceSpec { const TCHAR* Name; int32 Count; };
		const FResourceSpec ClusteredSpecs[] =
		{
			{ TEXT("Desc_OreIron_C"), 34 },
			{ TEXT("Desc_Stone_C"), 22 },
			{ TEXT("Desc_Coal_C"), 13 },
			{ TEXT("Desc_OreCopper_C"), 10 },
			{ TEXT("Desc_LiquidOil_C"), 6 }
		};
		const FResourceSpec NonClusteredSpecs[] =
		{
			{ TEXT("Desc_OreGold_C"), 8 },
			{ TEXT("Desc_RawQuartz_C"), 8 },
			{ TEXT("Desc_Sulfur_C"), 8 },
			{ TEXT("Desc_OreBauxite_C"), 8 },
			{ TEXT("Desc_OreUranium_C"), 4 },
			{ TEXT("Desc_SAM_C"), 4 }
		};

		int32 LocIdx = 0;
		for (const FResourceSpec& Spec : ClusteredSpecs)
		{
			for (int32 i = 0; i < Spec.Count; ++i)
			{
				const EResourcePurity Purity = static_cast<EResourcePurity>(i % 3);
				OutClusteredNodes.Add(MakeTestNode(LocIdx, FName(Spec.Name), Locations[LocIdx], Purity));
				++LocIdx;
			}
		}
		for (const FResourceSpec& Spec : NonClusteredSpecs)
		{
			for (int32 i = 0; i < Spec.Count; ++i)
			{
				const EResourcePurity Purity = static_cast<EResourcePurity>(i % 3);
				OutNonClusteredNodes.Add(MakeTestNode(LocIdx, FName(Spec.Name), Locations[LocIdx], Purity));
				++LocIdx;
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FClusteredNodesPlannerDeterminismTest,
	"ClusteredNodes.Planner.DeterminismAndInventory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FClusteredNodesPlannerDeterminismTest::RunTest(const FString& Parameters)
{
	using namespace ClusteredNodesPlannerTestsInternal;
	TArray<FClusteredNodeData> Clustered;
	TArray<FClusteredNodeData> NonClustered;
	BuildSyntheticMap(Clustered, NonClustered);

	const FClusteredNodesPlanResult PlanA = FClusteredNodesPlanner::BuildPlan(Clustered, NonClustered, 12345);
	const FClusteredNodesPlanResult PlanB = FClusteredNodesPlanner::BuildPlan(Clustered, NonClustered, 12345);

	TestTrue(TEXT("PlanA succeeded"), PlanA.bSucceeded);
	TestTrue(TEXT("PlanB succeeded"), PlanB.bSucceeded);
	TestEqual(TEXT("Total assignment count matches"), PlanA.PlannedLayout.Num(), Clustered.Num() + NonClustered.Num());
	TestEqual(TEXT("Determinism count matches"), PlanA.PlannedLayout.Num(), PlanB.PlannedLayout.Num());

	TSet<FSoftObjectPath> UniquePaths;
	for (int32 i = 0; i < PlanA.PlannedLayout.Num(); ++i)
	{
		TestEqual(TEXT("Deterministic DestinationNodePath"), PlanA.PlannedLayout[i].DestinationNodePath, PlanB.PlannedLayout[i].DestinationNodePath);
		TestEqual(TEXT("Deterministic ResourceClass"), PlanA.PlannedLayout[i].ResourceClass, PlanB.PlannedLayout[i].ResourceClass);
		TestEqual(TEXT("Deterministic Purity"), PlanA.PlannedLayout[i].Purity.GetValue(), PlanB.PlannedLayout[i].Purity.GetValue());
		TestFalse(TEXT("DestinationNodePath is non-null"), PlanA.PlannedLayout[i].DestinationNodePath.IsNull());
		UniquePaths.Add(PlanA.PlannedLayout[i].DestinationNodePath);
	}
	TestEqual(TEXT("Every destination path is unique"), UniquePaths.Num(), PlanA.PlannedLayout.Num());

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FClusteredNodesPlannerOilBiasTest,
	"ClusteredNodes.Planner.OilClusterBiasFixed",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FClusteredNodesPlannerOilBiasTest::RunTest(const FString& Parameters)
{
	using namespace ClusteredNodesPlannerTestsInternal;
	TArray<FClusteredNodeData> Clustered;
	TArray<FClusteredNodeData> NonClustered;
	BuildSyntheticMap(Clustered, NonClustered);

	// Node_0 belongs to the single 6-node cluster site (the largest site on the synthetic map).
	const FSoftObjectPath LargestSiteNodePath(TEXT("/Game/Test/Map.Map:PersistentLevel.Node_0"));

	constexpr int32 SeedCount = 50;
	int32 OilClaimsLargest = 0;
	int32 IronOrLimestoneClaimsLargest = 0;
	for (int32 Seed = 1; Seed <= SeedCount; ++Seed)
	{
		const FClusteredNodesPlanResult Plan = FClusteredNodesPlanner::BuildPlan(Clustered, NonClustered, Seed * 7919);
		TestTrue(TEXT("Plan succeeded across seeds"), Plan.bSucceeded);
		for (const FClusteredNodePlannedAssignment& Assignment : Plan.PlannedLayout)
		{
			if (Assignment.DestinationNodePath == LargestSiteNodePath)
			{
				if (Assignment.ResourceClass == FName(TEXT("Desc_LiquidOil_C")))
				{
					++OilClaimsLargest;
				}
				else if (Assignment.ResourceClass == FName(TEXT("Desc_OreIron_C"))
					|| Assignment.ResourceClass == FName(TEXT("Desc_Stone_C")))
				{
					++IronOrLimestoneClaimsLargest;
				}
				break;
			}
		}
	}

	// With proportional capacity weighting (Oil=6 of 85), Oil should claim the largest site rarely,
	// whereas Iron+Limestone (56 of 85) should claim it on the majority of seeds.
	TestTrue(
		FString::Printf(TEXT("Oil should not dominate the largest site (claimed %d/%d)"), OilClaimsLargest, SeedCount),
		OilClaimsLargest < SeedCount / 2);
	TestTrue(
		FString::Printf(TEXT("Iron/Limestone should frequently claim the largest site (claimed %d/%d)"), IronOrLimestoneClaimsLargest, SeedCount),
		IronOrLimestoneClaimsLargest > SeedCount / 3);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FClusteredNodesPlannerDispersionTest,
	"ClusteredNodes.Planner.NonClusteredDispersionAndFallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FClusteredNodesPlannerDispersionTest::RunTest(const FString& Parameters)
{
	using namespace ClusteredNodesPlannerTestsInternal;
	// Case A: Satisfiable 300 m dispersion across 150 m singleton pairs.
	{
		TArray<FClusteredNodeData> Clustered;
		TArray<FClusteredNodeData> NonClustered;
		BuildSyntheticMap(Clustered, NonClustered);

		FClusteredNodesPlanSettings Settings;
		Settings.ClusterGroupingRadius = 5000.0f;
		Settings.NonClusteredDispersionRadius = 30000.0f;

		const FClusteredNodesPlanResult Plan = FClusteredNodesPlanner::BuildPlan(Clustered, NonClustered, 4242, Settings);
		TestTrue(TEXT("300 m dispersion plan succeeded"), Plan.bSucceeded);
		TestEqual(TEXT("Effective dispersion radius met 300 m target"), Plan.EffectiveNonClusteredDispersionRadius, 30000.0f);

		const double RadiusSq = FMath::Square(30000.0);
		for (int32 i = 0; i < Plan.PlannedLayout.Num(); ++i)
		{
			if (FClusteredNodesPlanner::IsClusteredResource(Plan.PlannedLayout[i].ResourceClass))
			{
				continue;
			}
			for (int32 j = i + 1; j < Plan.PlannedLayout.Num(); ++j)
			{
				if (Plan.PlannedLayout[i].ResourceClass == Plan.PlannedLayout[j].ResourceClass)
				{
					const double DistSq = FVector::DistSquared(
						Plan.PlannedLayout[i].DestinationLocation,
						Plan.PlannedLayout[j].DestinationLocation);
					TestTrue(TEXT("Same non-clustered resources are separated by >300 m"), DistSq > RadiusSq);
				}
			}
		}
	}

	// Case B: Unsatisfiable 300 m (4 singletons mutually 100 m apart, only 2 non-clustered types -> K4 cannot be 2-colored).
	// Planner must step down cleanly instead of failing.
	{
		TArray<FClusteredNodeData> Clustered;
		TArray<FClusteredNodeData> NonClustered;

		// 4 vertices forming a 100 m tetrahedron/square (distances 100 m and 141 m: >50 m cluster radius, <300 m dispersion).
		const FVector TightQuad[4] =
		{
			FVector(0.0, 0.0, 0.0),
			FVector(10000.0, 0.0, 0.0),
			FVector(0.0, 10000.0, 0.0),
			FVector(10000.0, 10000.0, 0.0)
		};
		NonClustered.Add(MakeTestNode(0, FName(TEXT("Desc_Sulfur_C")), TightQuad[0]));
		NonClustered.Add(MakeTestNode(1, FName(TEXT("Desc_Sulfur_C")), TightQuad[1]));
		NonClustered.Add(MakeTestNode(2, FName(TEXT("Desc_OreGold_C")), TightQuad[2]));
		NonClustered.Add(MakeTestNode(3, FName(TEXT("Desc_OreGold_C")), TightQuad[3]));

		FClusteredNodesPlanSettings Settings;
		Settings.ClusterGroupingRadius = 5000.0f;
		Settings.NonClusteredDispersionRadius = 30000.0f;

		const FClusteredNodesPlanResult Plan = FClusteredNodesPlanner::BuildPlan(Clustered, NonClustered, 99, Settings);
		TestTrue(TEXT("Fallback plan succeeded when 300 m was unsatisfiable"), Plan.bSucceeded);
		TestTrue(
			TEXT("Fallback stepped down below 300 m"),
			Plan.EffectiveNonClusteredDispersionRadius < Settings.NonClusteredDispersionRadius);
		TestEqual(TEXT("All 4 non-clustered nodes assigned"), Plan.PlannedLayout.Num(), 4);
	}

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
