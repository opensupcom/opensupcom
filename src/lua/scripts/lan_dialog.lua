-- The button "LAN Game" of the main menu, and its dialog. Built once.
if rawget(_G, '__osc_lan_dialog_built') then
    return
end
rawset(_G, '__osc_lan_dialog_built', true)
local root = GetFrame(0)
if not root then
    return
end

local UIUtil = import('/lua/ui/uiutil.lua')
local LayoutHelpers = import('/lua/maui/layouthelpers.lua')
local Group = import('/lua/maui/group.lua').Group
local Bitmap = import('/lua/maui/bitmap.lua').Bitmap
local Edit = import('/lua/maui/edit.lua').Edit

local open = UIUtil.CreateButtonStd(root, '/widgets/small', 'LAN Game', 16)
LayoutHelpers.AtLeftTopIn(open, root, 40, 40)

local dialog = Group(root)
dialog.Width:Set(360)
dialog.Height:Set(220)
LayoutHelpers.AtCenterIn(dialog, root)

local background = Bitmap(dialog)
background:SetSolidColor('dd101018')
LayoutHelpers.FillParent(background, dialog)

local title = UIUtil.CreateText(dialog, 'LAN Game', 20, UIUtil.bodyFont)
LayoutHelpers.AtTopIn(title, dialog, 12)
LayoutHelpers.AtHorizontalCenterIn(title, dialog)

local address = Edit(dialog)
address.Width:Set(240)
address.Height:Set(28)
LayoutHelpers.AtTopIn(address, dialog, 60)
LayoutHelpers.AtHorizontalCenterIn(address, dialog)
if address.SetText then
    address:SetText('127.0.0.1')
end

local status = UIUtil.CreateText(dialog, 'idle', 14, UIUtil.bodyFont)
LayoutHelpers.AtBottomIn(status, dialog, 12)
LayoutHelpers.AtHorizontalCenterIn(status, dialog)

local host = UIUtil.CreateButtonStd(dialog, '/widgets/small', 'Host', 14)
LayoutHelpers.AtTopIn(host, dialog, 110)
LayoutHelpers.AtLeftIn(host, dialog, 40)

local join = UIUtil.CreateButtonStd(dialog, '/widgets/small', 'Join', 14)
LayoutHelpers.AtTopIn(join, dialog, 110)
LayoutHelpers.AtRightIn(join, dialog, 40)

local close = UIUtil.CreateButtonStd(dialog, '/widgets/small', 'Close', 14)
LayoutHelpers.AtBottomIn(close, dialog, 40)
LayoutHelpers.AtHorizontalCenterIn(close, dialog)

dialog:Hide()
open.OnClick = function()
    dialog:Show()
end
close.OnClick = function()
    dialog:Hide()
end
host.OnClick = function()
    status:SetText(LanHost() and 'hosting: waiting for player' or 'host failed')
end
join.OnClick = function()
    local ip = address.GetText and address:GetText() or '127.0.0.1'
    status:SetText(LanJoin(ip) and 'connecting to ' .. ip or 'join failed')
end
dialog.OnFrame = function(self, delta)
    if not self:IsHidden() then
        status:SetText(LanNetStatus())
    end
end
