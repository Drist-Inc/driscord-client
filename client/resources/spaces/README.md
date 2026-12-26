# Spaces starter catalog

Original programmatically authored pixel art, under the repository license.
Regenerate using `python3 scripts/gen_space_assets.py`; verify reproducibility
using `--check`. No third-party art or image-generation service is used.

Ground uses 32×32 indexed PNGs (opaque or with alpha), one per authored texture variant. The
renderer projects that same image into a 64×32 diamond for the top and clips
sheared side bands from finite slabs. Grass and wood are half a block thick
(16 screen pixels); stone is a full block (32 pixels). Neighbor interval
occlusion can leave two bands; outer borders expose the whole finite side.
Directional shading is applied while rendering; neither side orientation nor
height needs another image. World-coordinate selection chooses four actual
grass textures: plain,
tufts, clover and flowers with weights 70/18/10/2. The flower texture is rare
rather than a UV shift of plain grass. Cyclic and fixed selection are also
supported. Stone and wood keep one aligned texture so their joints connect.
Texture phase stays anchored across separated side bands. Grass uses
spatial noise without the former constant dark grid rows and columns. There
are six ground materials with nine texture images, and seventeen furniture
images. Each
furniture image is a 128×112 transparent 8-bit indexed PNG, pivot (64,96), at the
same 64×32 projection. Orientations 0–3 mean NE, SE, SW, NW; +x is SE and +y SW.
Turning selects another authored view, never a screen-space image rotation.
Planters use one shared view and permit horizontal mirroring. Other starter
assets keep four directional views. Asset appearance metadata selects the
available frames independently of the object's physical orientation.

Desk has a two-cell footprint; other floor objects occupy one cell. Computers
and mugs require support. Named desk slots use 1/16-cell local coordinates and
an elevation of 12/16 cell, matching its tabletop. Transparent margins do not
block avatar destinations. Per-object Blocks avatars defaults on; disabling it
permits avatar placement without changing the furniture footprint or support
slots. Mirroring changes both the rendered image and alpha picking. Catalog
geometry and alpha picking are separate.

The shape/box generator is an offline art authoring tool only; the application
renders these as ordinary 2D sprites. Sprites can be replaced later while
preserving their catalog IDs, footprint and support-slot contracts.

Natural stone (terrain 3) is a two-block chunk (32 world units / 64 screen
pixels deep). Its single 32×32 mineral texture repeats down the exposed sides.
Cyan/pink neon (4/5) are ultrathin panels (1 world unit / 2 screen pixels).
Their indexed PNGs have alpha 60 centers, alpha 230 inner rims and opaque
bright borders. They bypass directional darkening for an emissive appearance;
there is no dynamic light or bloom. Translucent neighbors do not cull faces
behind them. Transparency is visual: panels remain solid walkable terrain.

Natural stone uses periodic smooth mineral clouds and fine low-contrast grain,
with a local grey palette. Sharp per-pixel grain and sparse two-pixel mineral
flecks roughen the surface without a square patch grid.
