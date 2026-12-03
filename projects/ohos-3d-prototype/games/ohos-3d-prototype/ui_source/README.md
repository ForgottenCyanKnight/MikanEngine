# Original OHOS UI geometry

These files preserve UI geometry, colors, Chinese labels and draw order from
`ForgottenCyanKnight/MikanEngine-ohos`, commit
`26b899c040728b3ef3fc5af492f3d0b8d270b707`.

`settings_ui.h`, `inventory_ui.h` and `shop_ui.h` retain the original template
functions. `layout.h`, `save_ui.h`, `growth_ui.h` and `minimap_ui.h` replace renderer
member access with explicit state parameters. Their formulas retain physical
swapchain dimensions `w`, `h` and `min(w,h)`, without safe-area displacement or
reference-resolution scaling.

`Hud::SyncLayout(state)` calls these generators once per frame. `Hud::Geometry()`
exposes the generated rectangles, text runs, icons and hit regions. The source
`Layout()` functions supply both visible shapes and hit regions. The authored
`ui/hud.ui.json` contains 713 separate public CustomWidget nodes: 512 shape slots, 128 text
slots, four action-icon slots and 69 input targets (including the background
pointer layer). Slots are reused per screen rather than displayed together.
ECS nodes cache stable handles
and are synchronized to generated source geometry before input/render. Runtime
source formulas remain authoritative; editing only a JSON initial position does
not permanently replace a generated coordinate.

The source renderer submits all overlay shapes, then all icons, then all text.
The port preserves this with explicit layers. Text uses the original SDF atlas,
64 px em metrics, 45 px centering height, and fixed 2 px shadow offset. No TTF is
needed. All original UI Chinese glyphs are present in that atlas. Liquid glass
uses the public `Renderer2D::DrawGlassRect` and glass SDF title mode; disabling the
original setting retains source panel colors and geometry. Opacity is multiplied
by the project once, using the source default 80 percent.

Settings actions are `settings0` through `settings11`, with original indices.
Start emits `open-saves`; save actions are `new-game`, `select-save:0..2`,
`save-prev`, `save-next`, `toggle-delete`, `confirm-delete`, `cancel-delete` and
`close-saves`. Inventory emits `equip0..3`, `bag0..14`, `growth-toggle` and
`growth0..2`. Root gameplay code owns state changes and persistence.

Touch input retains source floating joystick capture, action capture until lift,
sprint toggle, per-event 50 px look clamping, derived two-finger pinch, menu taps
using the down position, and settings scrolling using the original 1.2 percent
height drag threshold. Root code consumes and resets look, zoom and scroll deltas.

The loading page follows the Vulkan backend's BuildUiGeometry branch: source
label at `.44h`, track/fill at `.56h`, progress clamped to `[0,1]`, retaining the
previous scene and UI settings. The source GLES backend has a different loading
page; its title/percentage layout is not mixed into the Vulkan layout.

Native UI checks cover drawable dimensions 1280x720, 2412x1084 and 720x1280,
independent move/look/action fingers, capture/cancel, settings drag scrolling,
inventory/growth/shop/save targets, loading bounds and retained command storage.
These checks do not establish Android device behavior or frame/pixel identity.
For liquid-glass capture boundaries see [the engine guide](../../../../../docs/LIQUID_GLASS.md).

The final native host scenario additionally passes 59 checks through 21 actual
Canvas clicks and 2 scroll drags, with zero fallback activations and clean exit.
It verifies a bounded source workflow; Android device acceptance is still
outstanding. See [the host integration audit](../gameplay/SOURCE_PARITY_AUDIT.md)
for the exercised and unexercised paths.
