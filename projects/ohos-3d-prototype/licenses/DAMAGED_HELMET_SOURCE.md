# Damaged Helmet source and attribution

The model and textures in `assets/models/DamagedHelmet/glTF/` are retained from
the reference MikanEngine-ohos project. The glTF descriptor is byte-identical to
the current Khronos sample descriptor; this identifies the rebuilt glTF version,
rather than assigning a license based only on the model name.

- Reference project commit: `26b899c040728b3ef3fc5af492f3d0b8d270b707`.
- [Khronos model README](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/DamagedHelmet/README.md),
  read on 2026-12-03; Git blob `1ed297e68c1a3239bfe937e9572fe3f753497955`.
- [Khronos glTF descriptor](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/DamagedHelmet/glTF/DamagedHelmet.gltf),
  Git blob `c61145a010f0571650a48daffd5fd3e99a80d9a6`, matching the retained file.
- Retained descriptor SHA-256:
  `efe99dfac198094a30c71dc02a4d3421f0eef6bf335aeb695daa4d62134cd93f`.

The following description and legal section are quoted from that Khronos README.
Its distinction between the rebuild/conversion and the earlier model is retained;
the two notices are not rewritten as a new blanket license for all media.

> The original model was built on an early draft of glTF 2.0 that did not become final.  This new model has been imported and re-exported from Blender to bring it into alignment with the final release glTF 2.0 specification.

## Upstream legal notice

&copy; 2018, ctxwing. [Creative Commons Attribution 4.0 International](https://creativecommons.org/licenses/by/4.0/legalcode)

 - ctxwing for Rebuild and conversion to glTF

&copy; 2016, theblueturtle_. [Creative Commons Attribution Non Commercial 4.0 International](https://creativecommons.org/licenses/by-nc/4.0/legalcode)

 - theblueturtle_ for Earlier version of model

## Use in this example

The copied descriptor, geometry and textures are not modified by this port.
Runtime material diagnostic views and scene transforms are engine behavior, not
changes to those source files. Original import hashes remain in
`assets/import-report.json`.

Both upstream attribution notices and license links accompany the example.
CC BY 4.0 requires appropriate attribution, a license link and indication of
changes when applicable. The separate CC BY-NC 4.0 notice permits sharing and
adaptation subject to attribution and its noncommercial condition. This learning
example does not assert commercial rights over material covered by that notice,
or infer that the rebuild attribution removes the earlier model's conditions.
The engine's software license does not replace these media notices.
