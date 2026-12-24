# Contributing to WarriorsReborn

Thanks for wanting to help. Bug reports, mods, fixes and new runtime features are all welcome.

## Branches

| Branch | What it holds |
| --- | --- |
| `develop` | Ongoing work. **Open every pull request against `develop`.** |
| `main` | Released versions only. It moves when a release is cut from `develop`. |

Releases are batched on purpose: every new build is scanned again by antivirus engines and some
flag it, so a quiet `main` does not mean the project is idle.

## Before you start

- For anything bigger than a small fix, open an issue first (or comment on an existing one) and
  say what you plan to do. That avoids two people building the same thing.
- One topic per pull request. Small PRs get reviewed and merged much faster than big ones.

## What can never be contributed

This repository is public and contains **no game data**. A pull request is closed, and the
content removed, when it adds:

- files from the game or derived from them: executables, scripts, text, textures, models,
  animations, audio, video, fonts, saves, disc images or dumps;
- decompiled or disassembled game code;
- anything taken from the **PlayStation 2 or PSP versions**: assets, upscales, or findings that
  depend on them. The runtime targets the Xbox release only;
- binaries of any kind: send the source and the build steps instead;
- private data: personal paths, IP addresses, e-mail addresses.

Content built from the game (texture packs, meshes) is made by each player from their own disc
with the tools in this repository; share the tool or the recipe, not the result (see
[docs/TEXTURE_PACKS.md](docs/TEXTURE_PACKS.md) and [docs/MODDING.md](docs/MODDING.md)).

`tools/check_public_tree.py` enforces most of this and runs in CI on every pull request.

## Making a change

1. Fork the repository and branch from `develop`.
2. Build and test as described in [Building from source](README.md#building-from-source).
3. Before opening the PR, run:

   ```sh
   python3 -m unittest discover -s tests -p 'test_*.py'
   python3 tools/check_public_tree.py
   ```

4. Open the pull request against `develop`, describing what changes for the player and how you
   tested it (which level, which mod, Windows or Linux).

## Code and commits

- Code, comments, commit messages and documentation are in English.
- Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/):
  `feat(runtime): ...`, `fix(launcher): ...`, `docs: ...`.
- Keep tests and documentation with the change that needs them. A new Lua function or mod
  option is documented in `docs/MODDING.md`.
- New mods go under `mods/`, off by default, with a `mod.ini` (see
  [docs/MODDING.md](docs/MODDING.md)).

## Reporting bugs

Open an issue with:

- the WarriorsReborn version and your OS (Windows, Linux, Steam Deck);
- what you did, what you expected and what happened;
- the log file (and the crash details, if it crashed);
- a screenshot when it shows the problem (screenshots are welcome; game files are not).

## Licence

By contributing you agree that your contribution is licensed under the
[GNU General Public License v3.0 or later](LICENSE), like the rest of the project.
