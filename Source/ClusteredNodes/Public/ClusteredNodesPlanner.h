#pragma once

#include "CoreMinimal.h"
#include "Resources/FGResourceNode.h"
#include "UObject/SoftObjectPath.h"
#include "ClusteredNodesPlanner.generated.h"

USTRUCT()
struct CLUSTEREDNODES_API FClusteredNodeData
{
	GENERATED_BODY()

	UPROPERTY()
	FSoftObjectPath NodeSoftPath;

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
struct CLUSTEREDNODES_API FClusteredNodePlannedAssignment
{
	GENERATED_BODY()

	UPROPERTY()
	FSoftObjectPath DestinationNodePath;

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

struct CLUSTEREDNODES_API FClusteredNodesPlanSettings
{
	/** Radius (cm) within which nodes form a single same-resource cluster site. Default: 50 m. */
	float ClusterGroupingRadius = 5000.0f;

	/**
	 * Target minimum separation (cm) between two nodes of the same non-clustered resource.
	 * If a dense map cannot satisfy this distance within the search budget, the planner steps
	 * down progressively toward ClusterGroupingRadius (which simplifies to a seeded shuffle).
	 * Default: 300 m.
	 */
	float NonClusteredDispersionRadius = 30000.0f;

	/** Maximum backtracking visits per candidate dispersion radius before stepping down. */
	int32 MaxDispersionSearchSteps = 50000;
};

struct CLUSTEREDNODES_API FClusteredNodesPlanResult
{
	bool bSucceeded = false;
	TArray<FClusteredNodePlannedAssignment> PlannedLayout;
	int32 DestinationComponentCount = 0;
	int32 MultiNodeComponentCount = 0;
	int32 ClusterDestinationCount = 0;
	int32 SingletonComponentCount = 0;
	int32 NonClusteredResourceCount = 0;
	int32 NonClusteredDestinationCount = 0;
	float EffectiveNonClusteredDispersionRadius = 0.0f;
	FString FailureReason;
};

/** Pure layout planner for ClusteredNodes; operates on value data with no UWorld/AActor dependency. */
class CLUSTEREDNODES_API FClusteredNodesPlanner
{
public:
	static bool IsClusteredResource(FName ResourceClass);

	static FClusteredNodesPlanResult BuildPlan(
		const TArray<FClusteredNodeData>& ClusteredNodes,
		const TArray<FClusteredNodeData>& NonClusteredNodes,
		int32 PlanningSeed,
		const FClusteredNodesPlanSettings& Settings = FClusteredNodesPlanSettings());
};
