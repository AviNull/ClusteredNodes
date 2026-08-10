#pragma once

#include "CoreMinimal.h"
#include "Command/ChatCommandInstance.h"
#include "ClusteredNodesRerollCommand.generated.h"

/** Server-routed SML chat command for the deliberately early-game-only node-layout reroll. */
UCLASS()
class CLUSTEREDNODES_API AClusteredNodesRerollCommand : public AChatCommandInstance
{
	GENERATED_BODY()

public:
	AClusteredNodesRerollCommand();

	virtual EExecutionStatus ExecuteCommand_Implementation(
		class UCommandSender* Sender,
		const TArray<FString>& Arguments,
		const FString& Label) override;
};
