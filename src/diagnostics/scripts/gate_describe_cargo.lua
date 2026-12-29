-- For the log: what the transport's GetCargo gives, beside the unit itself.
local count, first = 0, nil
for _, unit in __osc_tr:GetCargo() or {} do
    count = count + 1
    first = first or unit
end
local text = 'cargoCount=' .. count
if first then
    text = text .. ' type=' .. type(first) .. ' isSameTable=' .. tostring(first == __osc_cg) ..
        ' getVeterancyValue=' .. type(first.GetVeterancyValue) ..
        ' onAttachedToTransport=' .. type(first.OnAttachedToTransport) ..
        ' getBlueprint=' .. type(first.GetBlueprint) .. ' getPosition=' .. type(first.GetPosition)
end
return text .. ' | direct.getVeterancyValue=' .. type(__osc_cg.GetVeterancyValue) ..
    ' direct.onAttachedToTransport=' .. type(__osc_cg.OnAttachedToTransport)
