#include "ClusteredNodesRerollCommand.h"

#include "ClusteredNodes.h"
#include "ClusteredNodesSubsystem.h"
#include "Command/CommandSender.h"
#include "Engine/World.h"
#include "FGPlayerController.h"
#include "Player/SMLRemoteCallObject.h"
#include "Subsystem/SubsystemActorManager.h"

AClusteredNodesRerollCommand::AClusteredNodesRerollCommand()
{
	bOnlyUsableByPlayer = false;
	MinNumberOfArguments = 0;
	CommandName = TEXT("ClusteredNodes.Reroll");
	Aliases = { TEXT("cn.reroll") };
	Usage = FText::FromString(TEXT("/ClusteredNodes.Reroll [seed]"));
}

EExecutionStatus AClusteredNodesRerollCommand::ExecuteCommand_Implementation(
	UCommandSender* Sender,
	const TArray<FString>& Arguments,
	const FString& Label)
{
	TOptional<int32> RequestedSeed;
	if (Arguments.Num() > 1)
	{
		const FString UsageError = TEXT("ClusteredNodes reroll refused: expected at most one integer seed argument. Usage: /ClusteredNodes.Reroll [seed]");
		if (Sender)
		{
			Sender->SendChatMessage(UsageError, FLinearColor::Red);
		}
		return EExecutionStatus::BAD_ARGUMENTS;
	}
	if (Arguments.Num() == 1)
	{
		int32 ParsedSeed = 0;
		const FString TrimmedSeed = Arguments[0].TrimStartAndEnd();
		if (TrimmedSeed.IsEmpty() || !LexTryParseString(ParsedSeed, *TrimmedSeed))
		{
			const FString ParseError = FString::Printf(
				TEXT("ClusteredNodes reroll refused: '%s' is not a valid 32-bit integer seed. Usage: /ClusteredNodes.Reroll [seed]"),
				*Arguments[0]);
			if (Sender)
			{
				Sender->SendChatMessage(ParseError, FLinearColor::Red);
			}
			return EExecutionStatus::BAD_ARGUMENTS;
		}
		RequestedSeed = ParsedSeed;
	}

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
		UE_LOG(LogClusteredNodes, Error, TEXT("%s"), *Result);
		if (Sender)
		{
			Sender->SendChatMessage(Result, FLinearColor::Red);
		}
		return EExecutionStatus::UNCOMPLETED;
	}

	const bool bIsPlayerSender = Sender ? Sender->IsPlayerSender() : true;
	const FString RequesterName = Sender ? Sender->GetSenderName() : TEXT("[unknown]");
	const bool bSucceeded = ClusteredNodesSubsystem->ExecuteManualReroll(
		RequestingPlayer,
		RequesterName,
		Result,
		bIsPlayerSender,
		RequestedSeed);
	if (Sender)
	{
		Sender->SendChatMessage(Result, bSucceeded ? FLinearColor::Green : FLinearColor::Red);
	}

	// Notify other connected players in multiplayer sessions so everyone knows the map was rerolled.
	if (bSucceeded && GetWorld() && GetWorld()->GetNetMode() != NM_Standalone)
	{
		const FString BroadcastMessage = FString::Printf(
			TEXT("ClusteredNodes layout rerolled by %s (seed %d)."),
			*RequesterName,
			ClusteredNodesSubsystem->GetActiveSeed());
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			AFGPlayerController* PlayerController = Cast<AFGPlayerController>(It->Get());
			if (!PlayerController || PlayerController == RequestingPlayer)
			{
				continue;
			}
			if (USMLRemoteCallObject* RemoteCallObject = Cast<USMLRemoteCallObject>(
				PlayerController->GetRemoteCallObjectOfClass(USMLRemoteCallObject::StaticClass())))
			{
				RemoteCallObject->SendChatMessage(BroadcastMessage, FLinearColor::Green);
			}
		}
	}

	return bSucceeded ? EExecutionStatus::COMPLETED : EExecutionStatus::UNCOMPLETED;
}
