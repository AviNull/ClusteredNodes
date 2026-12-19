# ClusteredNodes

ClusteredNodes randomizes normal resource nodes into convenient same-resource clusters. It keeps the authored node locations fixed while changing resource class and purity through Satisfactory's native resource overrides.

## How it works

- A new save generates one layout and saves its seed. Normal reloads restore that saved layout and do not reroll it.
- Total resource counts and each resource's purity distribution are preserved dynamically for whatever normal nodes exist on the map.
- Multi-node sites within 50 m are reserved for clustered resources (Iron, Limestone, Coal, Copper, Oil) using capacity-weighted random selection so smaller-inventory resources like Oil do not dominate the largest sites.
- Non-clustered resources (Caterium, Quartz, Sulfur, Bauxite, Uranium, SAM) are placed on singleton sites with a 300 m same-resource dispersion radius (stepping down automatically on denser maps if needed).
- Adding ClusteredNodes to an existing save that already has Miners, Oil Extractors, Portable Miners, occupied nodes, or Radar Towers skips auto-randomization so existing factories are not disturbed.
- On normal saves and reloads, finite hand-mineable deposits linked to randomized solid nodes stay synced (including across World Partition streaming cells). Linked deposits whose randomized destination becomes non-solid (such as Oil) are removed cleanly.

## Chat commands

- `/ClusteredNodes.Info` (alias: `/cn.info`): Displays the active seed, initialization status, cluster/dispersion radii, linked-deposit policy, and live normal node counts.
- `/ClusteredNodes.Reroll [seed]` (alias: `/cn.reroll [seed]`): Deliberately generates a new layout early in a save, optionally using a specific 32-bit integer seed.
  - Server-authoritative: allowed for the standalone player, listen-server host, dedicated server console/RCON, or a server administrator.
  - Refuses to run if any randomized node is occupied (including vanilla extractors, modded extractors via `IsOccupied()`, and Portable Miners) or if any Radar Tower exists.
  - Successful multiplayer rerolls broadcast a notification to all connected players.
  - The first successful reroll permanently removes finite deposits authored as linked to randomized normal nodes (including as World Partition cells stream in). Independent deposits remain untouched.

## Compatibility

- Targets **Satisfactory 1.2.5.1 (CL#520140)** and **Satisfactory Mod Loader 3.12.1** (`UE 5.6.1-css-87` or newer).
- **Satisfactory 1.2 native node randomization:** If a native 1.2 distribution preset shifts resource counts so multi-node cluster sites cannot fit within the clustered resource pool (or non-clustered resources exceed singleton sites), ClusteredNodes aborts planning safely, logs the active preset, and skips auto-generation on future reloads instead of corrupting the save.
- **Multiplayer:** Server-authoritative with net dormancy flushing, replication updates, and resource scanner cache invalidation. Back up saves before adding or removing mods.

## Building & Testing

1. Set up the [Satisfactory Mod Loader](https://github.com/satisfactorymodding/SatisfactoryModLoader) `v3.12.1` Starter Project with Unreal Engine `5.6.1-css-87` and Wwise `2025.1.6`.
2. Clone this repository into `StarterProject/Mods/ClusteredNodes`.
3. Build `FactoryEditor` (or `-Module=ClusteredNodes`) via UnrealBuildTool.
4. Run the standalone planner unit tests headless via `UnrealEditor-Cmd`:
   ```bash
   UnrealEditor-Cmd FactoryGame.uproject -ExecCmds="Automation RunTests ClusteredNodes.Planner; Quit" -NullRHI -NoSound -Unattended -NoSplash -NoP4 -TestExit="Automation Test Queue Empty"
   ```
5. Package for release using Alpakit.
