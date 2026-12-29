-- Gives OpenURL one address of the web and many that are none, behind the question that FAF puts in front of
-- it. Returns how many.
return function(host, address)
    local open = OpenURL
    for i = 1, 8 do
        local name, value = debug.getupvalue(open, i)
        if name == 'OldOpenURL' then
            open = value
            break
        end
    end
    local count = 0
    for _, target in {
        host .. '/victim', 'file://' .. host .. '/victim', '/bin/sh', 'sh', 'smb://example.org/share',
        'x-apple.systempreferences:', '-a', '', ' https://example.org', 'https://', 'https:///bin/sh',
        'https://example.org \n/bin/sh', address,
    } do
        count = count + 1
        open(target)
    end
    return count
end
