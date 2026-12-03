# Reference resource provenance

Source: https://github.com/ForgottenCyanKnight/MikanEngine-ohos
Commit: 26b899c040728b3ef3fc5af492f3d0b8d270b707

- This published engine example copies selected resources from the same-author reference project. Its source and build are published at the project owner's request; that publication does not relicense the reference repository's complete media as SDL/Zlib or CC0.
- Pistol and Sword are Quaternius assets with upstream CC0 notices retained.
- Quaternius AnimationLibrary_Standard is retained from the same-author reference. The runtime GLB preserves every primitive and remaps the M_Joints joint-gap primitive to M_Main exactly as both source RHIs do; skin, bones, animation samples and binary geometry data are unchanged. The unmodified GLB remains in the reference checkout rather than duplicating it in the APK. The reference embeds no per-file license text for this GLB; source author/pack attribution is retained here, without claiming that its SDK/repository license governs the asset.
- EZ-Tree code license and texture attribution are retained separately. Generated scene GLBs remain traceable to the reference commit.
- The Chest GLB embeds attribution to Theo Kain, CC-BY-4.0, https://sketchfab.com/3d-models/old-roman-style-treasure-chest-animated-a4f29fc04137433e8eb5470ddb75d311 . Its embedded original attribution remains unmodified.
- DamagedHelmet retains the Khronos sample model and textures. The retained glTF descriptor exactly matches Khronos blob `c61145a010f0571650a48daffd5fd3e99a80d9a6`. [DAMAGED_HELMET_SOURCE.md](DAMAGED_HELMET_SOURCE.md) preserves the official distinction and notices: ctxwing's rebuild/conversion is credited under CC BY 4.0, and theblueturtle_'s earlier model under CC BY-NC 4.0. Preserve both attributions and applicable conditions, including the noncommercial condition for material covered by CC BY-NC; this example does not grant commercial rights or claim that the engine's license overrides either notice.
- Skybox, audio, action icons and terrain textures are retained from this reference with original hashes. Their individual notices are not present in the source tree.
- The source SDF bitmap atlas is generated from simhei.ttf (tools/gen_sdf_font.py); no TTF is packaged here, and no open-font license is asserted for that source.
- The original offline HTML laboratory is retained in `assets/html/`, including its two bundled three.js builds. The three.js MIT notice remains at `assets/html/vendor/three/LICENSE`; [HTML-LAB-SOURCE.json](HTML-LAB-SOURCE.json) records the original files and hashes.
- Asset-specific sources and notices remain separate from the engine's software license. Missing individual notices are recorded above rather than replaced with an invented license or a blanket distribution grant. The example is published for learning and engine demonstration; downstream reuse must observe the applicable rights of each resource.
