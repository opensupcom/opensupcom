// Console variables that FAF's program adds, by hand: tools/dump_console_registry.py cannot
// find them, because they are added in another way than retail's. The names are in FAF's exe
// since 2026 (0x00be56c0) and not in older ones or in the original. Here for both games, where
// a name that nobody uses does no harm. Only ui_StrategicIconScale is set by a script, for the
// option "Scale strategic icons".

OSC_CVAR("ui_StrategicIconScale", Float, UI,
         "FAF 3836: multiplies strategic-icon draw size; options.lua offers "
         "1.0 / 1.5 / 2.0. Read by StrategicIconRenderer.")
OSC_CVAR("ui_DepositIconScale", Float, UI,
         "FAF 3836: mass/energy deposit icon size multiplier. Announced in "
         "FAF's changelog; no shipped script calls it yet.")
OSC_CVAR("ui_ProjectileIconScale", Float, UI,
         "FAF 3836: projectile icon size multiplier. Announced in FAF's "
         "changelog; no shipped script calls it yet.")
