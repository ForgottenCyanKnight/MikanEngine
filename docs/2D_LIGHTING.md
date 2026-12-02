# Optional 2D sprite illumination

`Rendering/LightField2D.h` supplies a compact-support radial light field. It is
created and filled by the game; no default light, render target or 3D lighting
service is started. Positions and radii use the caller's coordinate system.

```cpp
Rendering2D::LightField2D lights;
lights.lights.push_back({{160, 90}, 96, {.5f, .4f, .25f}, 1});
Rendering2D::DrawLitSprite(renderer, position, size, texture, uv0, uv1,
    ambientTint, lights, layer);
```

Include `Rendering/LitSprite2D.h` for this helper. It adds sampled light to the
sprite's tint, preserving alpha and mirrored atlas UVs. It subdivides only the
visible affected part of a sprite into vertex-colored triangles. Empty or
non-intersecting fields use the ordinary sprite path. The spacing defaults to
8 canvas units, with a maximum of 64 segments on each axis. Renderer batching,
transforms, clipping and submission order apply to both paths.

The helper operates in authored/display RGB, matching the ordinary bitmap
pipeline. It is not HDR radiance, normal mapping or an occlusion/shadow solver.
Applications choose affected layers; skies and distant backgrounds can remain
unlit. Project world-space emitters through the same camera as their sprites,
so moving the camera does not detach the lighting.

`SpriteCapture2D::BeginWithMaterials(..., shaderModes, clear)` explicitly opts a
pixel-camera capture into material variants. `5u` requests bitmap mode 0 and
additive bitmap mode 2. The existing `Begin(...)` keeps its original ABI and
requests only ordinary bitmap rendering. These gamma captures currently
support modes 0 and 2. Additive fire can use
`PushTransform(identity, 1, BlendMode2D::Additive)` around its submissions.

Capture illuminated world sprites and flame before a water/reflection pass;
keep the HUD outside that capture. This allows a reflection to sample the
same lighting without independently approximating light positions.

`light_field_2d` checks finite inputs, radial boundaries, overlapping lights and
camera projection. GPU readback should also check mirrored UVs, mixed
quad/triangle order, additive capture and the actual target's color format.
