-- Reports each import: note(file, was it loaded already?). The mark is on the function, since
-- import.lua is loaded more than once and brings the plain one back. rawget throughout, because
-- reading an unknown global raises.
return function(note)
    local original = rawget(_G, 'import')
    if original == nil or rawget(_G, '__osc_import_orig') == original then
        return
    end
    rawset(_G, '__osc_import_orig', original)
    rawset(_G, 'import', function(name)
        local key = string.lower(name)
        local loaded = rawget(_G, '__modules')
        note(key, loaded ~= nil and loaded[key] ~= nil)
        -- A tail call, so that results, errors and yields pass through.
        return original(name)
    end)
end
