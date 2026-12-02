# Credits

Grand Aster by Vsevolod ([Avrutskiy](https://github.com/Avrutskiy)) uses a modified version of [Unsampled Piano](https://github.com/mgth/unsampled-piano) by Mathieu Grenet and contributors. The Grand Aster changes through December 2026 include the wire-force source, the reduced stereo renderer and the Audio Unit instrument.

The software is licensed under [GPL-3.0-or-later](LICENSE). The included [Apple AudioUnitSDK](https://github.com/apple/AudioUnitSDK/tree/bd98b31feff57a15989fcfab4cd86dc63382b1ac) retains its [Apache 2.0 license](vendor/apple/LICENSE.txt). Rust dependency notices are in [THIRD_PARTY.txt](THIRD_PARTY.txt).

## Physical references

- [Grand piano 4/6 Cast iron plate](https://3dwarehouse.sketchup.com/model/6a6aab9e-ec09-46ea-8b03-c3624d9dbb77/Grand-piano-46-Cast-iron-plate) by **micmeurisse** informed the frame calculations and the adapted string lengths and support positions. See the [3D Warehouse model terms](https://3dwarehouse.sketchup.com/tou#license).
- [Grand Piano](https://sketchfab.com/3d-models/grand-piano-159b0bd1ef114b32888d9d39885cac68) by [Amatsukast](https://x.com/amatsukast), [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/), served as a visual check on the two levels of crossing strings.
- A. Stulov, [Experimental and computational studies of piano hammers](https://www.ioc.ee/~stulov/actaa2005.pdf), Table 3, informed the felt response.

The instrument uses derived numerical parameters and response tables. The original CAD models, meshes and textures are excluded. The software license does not relicense those reference works.
