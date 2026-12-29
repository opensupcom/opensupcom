-- An edit of the game that has the focus, in _kf_edit.
local edit = import('/lua/maui/edit.lua').Edit(GetFrame(0))
edit.Left:Set(500)
edit.Top:Set(500)
edit.Width:Set(200)
edit.Height:Set(20)
edit.Depth:Set(2300003)
rawset(_G, '_kf_edit', edit)
edit:AcquireFocus()
