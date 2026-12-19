#include "ClusteredNodesInfoCommand.h"

#include "ClusteredNodes.h"
#include "ClusteredNodesSubsystem.h"
#include "Command/CommandSender.h"
#include "Subsystem/SubsystemActorManager.h"

AClusteredNodesInfoCommand::AClusteredNodesInfoCommand()
{
	bOnlyUsableByPlayer = false;
	MinNumberOfArguments = 0;
	CommandName = TEXT("ClusteredNodes.Info");
	Aliases = { TEXT("cn.info") };
	Usage = FText::FromString(TEXT("/ClusteredNodes.Info"));
}

EExecutionStatus AClusteredNodesInfoCommand::ExecuteCommand_Implementation(
	UCommandSender* Sender,
	const TArray<FString>& Arguments,
	const FString& Label)
{
	USubsystemActorManager* SubsystemManager = GetWorld()
		? GetWorld()->GetSubsystem<USubsystemActorManager>()
		: nullptr;
	AClusteredNodesSubsystem* ClusteredNodesSubsystem = SubsystemManager
		? SubsystemManager->GetSubsystemActor<AClusteredNodesSubsystem>()
		: nullptr;

	if (!ClusteredNodesSubsystem)
	{
		const FString ErrorMessage = TEXT("ClusteredNodes info unavailable: subsystem is not active.");
		UE_LOG(LogClusteredNodes, Error, TEXT("%s"), *ErrorMessage);
		if (Sender)
		{
			Sender->SendChatMessage(ErrorMessage, FLinearColor::Red);
		}
		return EExecutionStatus::UNCOMPLETED;
	}

	const FString Summary = ClusteredNodesSubsystem->BuildWorldStatusSummary();
	if (Sender)
	{
		Sender->SendChatMessage(Summary, FLinearColor::Green);
	}
	return EExecutionStatus::COMPLETED;
}
