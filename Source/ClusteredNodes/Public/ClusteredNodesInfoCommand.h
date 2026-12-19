#pragma once

#include "CoreMinimal.h"
#include "Command/ChatCommandInstance.h"
#include "ClusteredNodesInfoCommand.generated.h"

/** Reports the active ClusteredNodes seed, status, dispersion radius, and live node summary. */
UCLASS()
class CLUSTEREDNODES_API AClusteredNodesInfoCommand : public AChatCommandInstance
{
	GENERATED_BODY()

public:
	AClusteredNodesInfoCommand();

	virtual EExecutionStatus ExecuteCommand_Implementation(
		class UCommandSender* Sender,
		const TArray<FString>& Arguments,
		const FString& Label) override;
};
