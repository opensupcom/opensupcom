-- Loads one of the AI's own files. A broken one does not stop the others.
return function(file)
    local ok, err = pcall(import, file)
    if not ok then
        WARN('AI preload: ' .. file .. ' failed: ' .. tostring(err))
    end
end
