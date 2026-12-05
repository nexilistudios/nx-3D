# Weapon models

`ak47.obj`, `m16.obj`, `glock.obj`, `usp.obj`, `deagle.obj`, `mp5.obj`, `m60.obj`, `awp.obj`, `shotgun.obj`, and `launcher.obj` are
original low-poly models. They point along +Z and
use +Y as up. Each MTL material uses a 1-pixel PNG swatch because
the Vulkan OBJ renderer reads diffuse textures.

The models are used both in first person and as
dropped pickups. Team assignment, scale, and placement are in
`client/gamemode/weapon_profiles.hh`.

Each firearm also has `_body.obj`, `_magazine.obj`, and `_bolt.obj`
pieces. The three pieces render together while held. The bolt is the
part that works the action: the slide on pistols, the pump on the shotgun,
the bolt handle on the AWP, the breech latch on the launcher, and the charging
handle on the other guns. It travels back along -Z after each shot and is
racked at the end of a reload, after the magazine (a shell on the shotgun)
drops out and seats again. The unsplit OBJ remains available for ground
pickups.

`knife.obj` and `grenade.obj` are small hand-authored utility models. Their
materials reuse the firearm swatches.
