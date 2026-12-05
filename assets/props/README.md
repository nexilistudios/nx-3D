# OBJ props for the 3D editor

`example_crate.obj` is an original low-poly supply crate with wooden panels,
metal corner bars, and a yellow label. Its material file and three tiny texture
swatches are included.
`editor_sphere.obj` is the built-in sphere primitive. The barrel, barrier,
pallet, pillar, and traffic cone are also built-in models.

Open the example playground:

```sh
./build/client/nx_3D_client --map-editor --map assets/maps/editor_example/map.brush
```

Press **P** to open the object library, choose **Models**, then click a model and
click the map to place it. Select it, then drag,
rotate with **R**, resize a face with the mouse wheel, or duplicate with **Ctrl+D**.
**C** switches between box collision and a decorative model. **Ctrl+S** saves.

For another model, create a folder such as `assets/props/my_model/` and put its
OBJ, MTL, and textures there. The OBJ should name its MTL with `mtllib`; the MTL
should use relative `map_Kd` texture paths. Reopen the editor, choose the model
in the object library. Models need nonzero width, height, and depth.
Models without an MTL or diffuse textures use the engine's white fallback.

Placement dimensions are world-space box sizes, independent of the OBJ's source
units and origin. Nonuniform resizing stretches the mesh to that box. The
built-in sphere uses matching sphere collision and picking; other OBJ models
use their rotated bounding box. Ship all
referenced assets together with the map.

Placements are stored in the same `.brush` file as versioned comment records:

```text
# nx3d-model-v1 "props/example_crate.obj" 0 32 64 32 32 32 15 1
```

The values are asset path, center XYZ, half extents XYZ, yaw in degrees, and solid
flag. Both native 3D and top-down editors preserve these records when saving.
