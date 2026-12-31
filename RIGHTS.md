# Rights and acknowledgements

Black & White was created by Lionhead Studios. This is an unofficial community remaster. The game, its names and its original content belong to their respective rights holders. A copy of the game is required to play.

**Forking is explicitly permitted.** The project owner gives everyone permission to fork this repository and develop their own version from it, without asking first. The main project is unlikely to be maintained.

That permission applies to the remaster's original work in this repository. It grants nothing over Black & White itself, which belongs to its rights holders, or over third-party components. Those keep their own terms, so keep their notices with any fork.

**Third-party licences.** [THIRD-PARTY-NOTICES.txt](licenses/THIRD-PARTY-NOTICES.txt) has the credits and the full text of every licence that ships with the playable mod: RTX Remix and DXVK, the NVIDIA and Intel SDKs, the runtime and graphics libraries, and the fonts. The [folder](licenses/) also holds each one as a file of its own. Most of those components are only in the mod, not in this repository.

| Component | Attribution and terms |
| --- | --- |
| Modified DXVK-Remix source and shaders | NVIDIA and the DXVK contributors. Changes are carried as an explicitly modified patch. See [NVIDIA MIT terms](renderer/LICENSE-MIT), [DXVK zlib/libpng notice](renderer/LICENSE) and [upstream third-party notices](renderer/ThirdPartyLicenses.txt). |
| xxHash | Yann Collet. The [source header](render-bridge/src/render-bridge/asi-build-v1/xxhash.h) retains its licence notice. |
| dxwrapper configuration | See the [dxwrapper notices](configuration/dxwrapper-LICENSE.txt). The wrapper binaries are separate dependencies. |
| Weather data | Weather data by [Open-Meteo.com](https://open-meteo.com/) (CC BY 4.0), obtained by the optional launcher service. It can also use [ipwho.is](https://ipwho.is/) and [GeoJS](https://get.geojs.io/) for approximate location. No service data is bundled. |

Thanks to the Black & White community, the developers of RTX Remix, DXVK and dxwrapper, and the artists and testers who helped shape the remaster. ChatGPT, Claude and Gemini assisted with development and review.

The directory names and identifiers in the code describe integration points. They do not grant access to separate game files, third-party SDKs, texture scans or replacement art. Check the terms of each dependency and each asset you supply separately.
