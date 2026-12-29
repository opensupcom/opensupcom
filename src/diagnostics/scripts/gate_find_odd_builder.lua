-- A builder that can build something only by a category string with a name that no blueprint has, and what.
local hand = __osc_by_hand
for _, id in hand.units do
    local texts = (__blueprints[id].Economy or {}).BuildableCategory or {}
    local plain, found = {}, nil
    for _, text in texts do
        if type(text) == 'string' and not hand.is_odd(text) then
            for product in string.gfind(hand.read(text), '%S+') do plain[product] = true end
        end
    end
    for _, text in texts do
        if type(text) == 'string' and hand.is_odd(text) then
            for product in string.gfind(hand.read(text), '%S+') do
                if not plain[product] then found = found or product end
            end
        end
    end
    if found then return id .. ' ' .. found end
end
return ''
