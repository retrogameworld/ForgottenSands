# Prince of Persia: The Forgotten Sands - ports and fixes

Unofficial fan projects for **Prince of Persia: The Forgotten Sands**: native ports of the Xbox 360 version for PC and
Android, a fix for the official PC release, and the PC release on Android through Winlator. Each one has its own folder,
its own version numbers and its own releases.

**No game files are included in any of them.** You need your own copy of the game.

This project is not affiliated with or endorsed by Ubisoft. Prince of Persia is a trademark of Ubisoft
Entertainment.

## Which download do I need?

| You have | You want to play on | Get | Newest release |
|---|---|---|---|
| The **Xbox 360 disc** (as a disc image, .iso) | Windows PC | [PC Port](pc-port) - native port, made by static recompilation | <!-- latest:pc -->[1.3.3](https://github.com/retrogameworld/ForgottenSands/releases/tag/v1.3.3)<!-- /latest --> |
| The **Xbox 360 disc** (as a disc image, .iso) | Android | [Android Port](android-port) - the same native port for 64-bit ARM | <!-- latest:android -->[1.4.7](https://github.com/retrogameworld/ForgottenSands/releases/tag/android-v1.4.7)<!-- /latest --> |
| The **PC game** (2010 PC release) | Windows PC (also Wine / Proton) | [PC Fix](pc-fix) - one `xinput1_3.dll` next to the game | <!-- latest:pcfix -->[1.0.1](https://github.com/retrogameworld/ForgottenSands/releases/tag/pcfix-v1.0.1)<!-- /latest --> |
| The **PC game** (2010 PC release) | Android (made for the AYN Odin 3) | [Odin Winlator](odin-winlator) - a ready-made Winlator for the game, PC Fix inside | <!-- latest:odin -->[1.0.65](https://github.com/retrogameworld/ForgottenSands/releases/tag/odin-v1.0.65)<!-- /latest --> |

All releases are on the [Releases](https://github.com/retrogameworld/ForgottenSands/releases) page. The tag says which
project a release belongs to: `pc-v...`, `android-v...`, `pcfix-v...`, `odin-v...`. Older PC Port releases are tagged
`v1.0` ... `v1.3.3`.

## What is where

| Folder | |
|---|---|
| [`pc-port`](pc-port) | PC Port: README, changelog |
| [`android-port`](android-port) | Android Port: README, changelog |
| [`recomp`](recomp) | the source code shared by the PC and Android ports, how to build them, third-party licences |
| [`pc-fix`](pc-fix) | PC Fix (FSFix): README, changelog, source, how to build |
| [`odin-winlator`](odin-winlator) | Odin Winlator: README, changelog, the app's own code and files, how to build |

## Reporting a problem

Open an [issue](https://github.com/retrogameworld/ForgottenSands/issues/new/choose) and pick the form for the project you
use; each form says which log file to attach.

Earlier, each project had its own repository: ForgottenSandsRecomp (now this one), ForgottenSandsRecomp-Android,
ForgottenSandsPCFix and ForgottenSands-Winlator. Their old releases stay there.

## Licence

GNU General Public License v3.0 (see [LICENSE](LICENSE)). Third-party components and their licences are listed in each
project's THIRD_PARTY.md ([ports](recomp/THIRD_PARTY.md), [PC Fix](pc-fix/THIRD_PARTY.md),
[Odin Winlator](odin-winlator/THIRD_PARTY.md)).
