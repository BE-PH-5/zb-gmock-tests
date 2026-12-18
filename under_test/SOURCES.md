# Where the files in under_test/ come from

These are copies of firmware from other repositories. The tests compile them exactly as they are, so if the original changes, I copy the new file over the old one here and rerun the tests.

| Folder | Source | Version |
| --- | --- | --- |
| `zbcore_cam/` | [zotbins/ZotbinsCore](https://github.com/zotbins/ZotbinsCore), branch `ben-zotbins-board-camera`, `my_camera_project/main/main.cpp` | commit `0c2ebb8` (2026-11-05), my new board camera program before the refactor |
| `zbcore_cam_refactored/` | [zotbins/ZotbinsCore](https://github.com/zotbins/ZotbinsCore), branch `ben-camera-refactor`, `my_camera_project/main/` (`main.cpp`, `camera_app.cpp`, `camera_app.h`, `camera_pins.h`) | commit `beeb31f` (2026-12-18), the same program after the refactor |
| `zb_camera_module/` | [BE-PH-5/zb-camera-module](https://github.com/BE-PH-5/zb-camera-module), `main/main.cpp` and `components/*/include/*.h` | commit `da6dc55` (2026-12-01) |
| `mcp23017hal/` | Mcp23017Hal, the ZotBins team's MCP23017 library for the ESP32-WROVER board (`library.properties`: author ZotBins), shared with permission: `Mcp23017.h`, `SonarMcp.h`, `SonarMcp.cpp`, `ZotBinsIo.h` | version 0.1.0 |

Each file is unchanged from its source. ZotbinsCore is MIT licensed. The Mcp23017Hal files belong to the ZotBins team. zb-camera-module is my own repository.

SHA-256 of each file as copied:

```
2472babcc6863da73267a07ab2bb4cdfa5aaef843bf5a2a46887ef4288c79042  mcp23017hal/Mcp23017.h
523525012700822217de0952fc26bcf4ae9cee3dcce5029fc25a3843ce7346eb  mcp23017hal/SonarMcp.cpp
1d6903345e62c5ee5195bcfbe907f94d241f2becf30ff586917957ae5931abcd  mcp23017hal/SonarMcp.h
22a28b43f2243f6e878cba377e8cfce51fd6758f7cdd5ed4afbdd0bc10e58023  mcp23017hal/ZotBinsIo.h
d95797e6a96abacda4e4d5205e797cb378d2d2c9e6b67927d3ef5eaa0b3b6280  zb_camera_module/include/board.h
0b44f62344222a83d8e92db014ab91b3041ffd34f637ab9f7ae8fe90a3a82c6d  zb_camera_module/include/board_cam_s3.h
28e089769768885ac4c02422185e63d310fe85d5758f7a2daa801851292baa9b  zb_camera_module/include/board_esp32cam.h
91b75a582fc001062c635fc016e8ee6d5165002a1d5ce6bcbfd4117aa5e7cccc  zb_camera_module/include/cam_source.h
d942d7f712b2eda6b15553cc0b2b3d30333be80b42859874ff5fb40ab0b78b55  zb_camera_module/include/classifier.h
547ad975abec5bb62ad5c1827aee7cb58e7cab718e610362654f831d666fdfd4  zb_camera_module/include/sim_console.h
760ec52abf625ff22645df905b5cc0daa55077d0f2789ab86ffd699941299294  zb_camera_module/include/zb_link.h
ae16499768bb6ac99785fafa4376fe7bbed19a2130fccd9646372a410424e8c0  zb_camera_module/main.cpp
56c8bef5d85b3a5b0b8d850957adecb6351f52e7099704a3dd045039e59fca59  zbcore_cam/main.cpp
81ebef16a83c4d6ee10b087e7e4354e3b460198255eddbf30c9b6816cad8af7c  zbcore_cam_refactored/camera_app.cpp
97c256e0913b7af1cbb33686cd447bb7c841f97b6db713d5d43dd1a8f9158fab  zbcore_cam_refactored/camera_app.h
23ae34e45fdead14210935e3a286512b1da530bf4b35a76cb6663bdc6b0314dd  zbcore_cam_refactored/camera_pins.h
ff10a9bb9600df1166597f72b942a9ac8ae1ed04869a388ca9de5a31bdce5f19  zbcore_cam_refactored/main.cpp
```
