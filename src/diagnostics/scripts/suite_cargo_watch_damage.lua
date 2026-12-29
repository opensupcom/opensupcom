-- Counts how often the transport's OnDamage is called and how often it raises, and keeps the first
-- error.
__osc_cv_ondmg, __osc_cv_ondmg_err, __osc_cv_first = 0, 0, 'none'
local transport = rawget(_G, '__osc_cv_tr')
local old = transport.OnDamage
transport.OnDamage = function(self, ...)
    __osc_cv_ondmg = __osc_cv_ondmg + 1
    local ok, why = pcall(old, self, unpack(arg))
    if not ok then
        __osc_cv_ondmg_err = __osc_cv_ondmg_err + 1
        if __osc_cv_first == 'none' then
            __osc_cv_first = tostring(why)
        end
    end
end
