// Copyright Epic Games, Inc. All Rights Reserved.

#include "ClusteredNodes.h"

DEFINE_LOG_CATEGORY(LogClusteredNodes);

#define LOCTEXT_NAMESPACE "FClusteredNodesModule"

void FClusteredNodesModule::StartupModule()
{
}

void FClusteredNodesModule::ShutdownModule()
{
	// This function may be called during shutdown to clean up your module.  For modules that support dynamic reloading,
	// we call this function before unloading the module.
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FClusteredNodesModule, ClusteredNodes)
