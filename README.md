# Clan Bomber for PS5

Native PS5 homebrew port of the GPL ClanBomber 2 SDL2 lineage, with local CPU matches and selectable character skins.

**Project status (December 2, 2026): dormant.** The owner is happy with the game; development is paused unless a future feature such as additional mascots justifies reopening. Existing releases remain available.

## PS5 release and setup

Download **Clan Bomber 2.0** from [the release page](https://github.com/GUMMIBRI/ClanBomber-PS5/releases/tag/v2.0). Extract the complete `PPSA77028` folder into `homebrew` at the root of USB0, then launch through your homebrew launcher. Preserve existing saves and settings when updating.

In **New Game → Local Player Setup**, assign the first joystick to a human player and another player to CPU, then select **Start Local**. Move with D-pad/left stick, plant bombs with Cross or Circle, pause with Options, and advance results with Cross. CPU difficulty is selectable in New Game.

The PS5 roster includes the original skins plus **SUSE, GNU, Wilber (GIMP), Red Hat and Mandrake**. See `characters/README.md` for the skin format.

## Source and preserved work

- [Released r32 source snapshot](https://github.com/GUMMIBRI/ClanBomber-PS5/tree/archive/ps5-r32-source-20261202/ps5-native/r32-source-snapshot): text sources from the published source companion. 2.0 uses the same r32 executable and assets as 1.2, with version metadata updated.
- [Full r32 source companion](https://github.com/GUMMIBRI/ClanBomber-PS5/releases/tag/v1.2): includes retained build inputs, dependency sources and notices. The source notes disclose remaining clean-rebuild and dependency-correspondence limitations.
- [Desktop work](https://github.com/GUMMIBRI/ClanBomber-PS5/tree/desktop-ports-20261127) and [Android work](https://github.com/GUMMIBRI/ClanBomber-PS5/tree/android-port-20261127) remain on their existing branches.
- `ps5-native/historical-working-tree/` preserves an older r26-era uncommitted patch. It is not the released r32 source and is not newly qualified.

The root source tree retains earlier development history; do not assume it recreates the released 2.0 binary. [PS5 build notes](ps5-native/BUILD.md) and the release companion describe the retained recipes and limitations. A private NAS archive preserves local worktrees, builds and supporting evidence; private machine paths are not required for normal installation.

## Credits and licenses

Based on [the SDL2 fork](https://github.com/viti95/ClanBomber2), vendored through [the Switch port](https://github.com/Mayo0x0/Clanbomber2-Nintendo-Switch-Port). Original ClanBomber credits include Andreas Hundt and Denis Oliver Kropp. See [asset provenance](ASSET-PROVENANCE.md), [upstream credits](upstream/README), and the supplied licenses.

<!-- gummibri-kofi -->
## Support GUMMIBRI's port work

If you would like to support GUMMIBRI's work on this fork, [buy a coffee on Ko-fi](https://ko-fi.com/gummibri). Support is optional.

[<img src="https://raw.githubusercontent.com/GUMMIBRI/parasite-eve-ps5/main/docs/support/kofi.svg" alt="Scan to support GUMMIBRI on Ko-fi" width="160" height="160">](https://ko-fi.com/gummibri)

https://ko-fi.com/gummibri
<!-- /gummibri-kofi -->
