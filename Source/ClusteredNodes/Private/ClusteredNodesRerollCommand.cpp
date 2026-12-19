#include "ClusteredNodesRerollCommand.h"

#include "ClusteredNodesSubsystem.h"
#include "Command/CommandSender.h"
#include "FGPlayerController.h"
#include "Subsystem/SubsystemActorManager.h"

AClusteredNodesRerollCommand::AClusteredNodesRerollCommand()
{
	bOnlyUsableByPlayer = false;
	MinNumberOfArguments = 0;
	CommandName = TEXT("ClusteredNodes.Reroll");
	Usage = FText::FromString(TEXT("/ClusteredNodes.Reroll"));
}

EExecutionStatus AClusteredNodesRerollCommand::ExecuteCommand_Implementation(
	UCommandSender* Sender,
	const TArray<FString>& Arguments,
	const FString& Label)
{
	AFGPlayerController* RequestingPlayer = Sender ? Sender->GetPlayer() : nullptr;
	USubsystemActorManager* SubsystemManager = GetWorld()
		? GetWorld()->GetSubsystem<USubsystemActorManager>()
		: nullptr;
	AClusteredNodesSubsystem* ClusteredNodesSubsystem = SubsystemManager
		? SubsystemManager->GetSubsystemActor<AClusteredNodesSubsystem>()
		: nullptr;

	FString Result;
	if (!ClusteredNodesSubsystem)
	{
		Result = TEXT("ClusteredNodes reroll refused: subsystem is unavailable.");
		UE_LOG(LogTemp, Error, TEXT("%s"), *Result);
		if (Sender)
		{
			Sender->SendChatMessage(Result, FLinearColor::Red);
		}
		return EExecutionStatus::UNCOMPLETED;
	}

	const bool bIsPlayerSender = Sender ? Sender->IsPlayerSender() : true;
	const bool bSucceeded = ClusteredNodesSubsystem->ExecuteManualReroll(
		RequestingPlayer,
		Sender ? Sender->GetSenderName() : TEXT("[unknown]"),
		Result,
		bIsPlayerSender);
	if (Sender)
	{
		Sender->SendChatMessage(Result, bSucceeded ? FLinearColor::Green : FLinearColor::Red);
	}
	return bSucceeded ? EExecutionStatus::COMPLETED : EExecutionStatus::UNCOMPLETED;
}
