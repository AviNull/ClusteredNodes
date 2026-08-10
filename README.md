# ClusteredNodes

ClusteredNodes randomizes normal resource nodes into convenient same-resource clusters. It keeps the authored node locations fixed while changing resource class and purity through Satisfactory's native resource overrides.

## How it works

- A new save generates one layout. Normal reloads restore that saved layout and do not reroll it.
- Total resource counts and each resource's purity distribution are preserved.
- Cluster placement follows the mod's 50 m clustering rules.
- Normal generation and normal reloads preserve finite deposits linked to randomized normal nodes.

## Installation and use

Install ClusteredNodes through Satisfactory Mod Manager, or install the release archive for your platform together with its SML dependency. Start or load a save normally; there is no configuration or UI at this time.

Early in a save, `/ClusteredNodes.Reroll` deliberately generates a new layout. It is server-authoritative: in multiplayer only a server administrator may use it. The command refuses to run if any randomized node has an extractor or Portable Miner, or if a Radar Tower exists. It never runs automatically during loading.

The first successful reroll permanently removes finite deposits authored as attached to randomized normal nodes. This is intentional: finite deposits cannot safely follow arbitrary rerolls, especially when a destination becomes Oil. Deposits not authored as linked to one of those normal nodes are independent and remain untouched. Back up your saves before adding or removing mods.

## Multiplayer

ClusteredNodes is designed to be server-authoritative and uses Satisfactory's native replication for randomized resource nodes and linked deposits. Multiplayer and dedicated-server behavior has not yet been runtime-tested, so multiplayer support should currently be considered experimental.

## Compatibility

ClusteredNodes 1.1.0 targets Satisfactory 1.2 and Satisfactory Mod Loader 3.12 or newer.
