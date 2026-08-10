# ClusteredNodes

ClusteredNodes randomizes normal resource nodes into convenient same-resource clusters. It keeps the authored node locations fixed while changing resource class and purity through Satisfactory's native resource overrides.

## How it works

- A new save generates one layout. Normal reloads restore that saved layout and do not reroll it.
- Total resource counts and each resource's purity distribution are preserved.
- Cluster placement follows the mod's 50 m clustering rules.
- Deposits linked to randomized normal nodes are updated to match.

## Installation and use

Install ClusteredNodes through Satisfactory Mod Manager, or install the release archive for your platform together with its SML dependency. Start or load a save normally; there is no configuration or UI at this time.

ClusteredNodes has no deliberate reroll feature currently. Back up your saves before adding or removing mods.

## Multiplayer

ClusteredNodes is designed to be server-authoritative and uses Satisfactory's native replication for randomized resource nodes and linked deposits. Multiplayer and dedicated-server behavior has not yet been runtime-tested, so multiplayer support should currently be considered experimental.

## Compatibility

ClusteredNodes 1.0.0 targets Satisfactory 1.2 and Satisfactory Mod Loader 3.12 or newer.
