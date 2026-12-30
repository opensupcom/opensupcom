-- What the films of a mission ask of the camera. 'watch' begins to write it down. 'order' gives
-- the last order: where it goes, or where the unit is that it follows, with which zoom, and
-- whether it follows. 'waits' gives for each wait the seconds that were asked and those it took.
return function(what)
    if what == 'watch' then
        local film = { waits = '' }
        rawset(_G, 'osc_film', film)
        local Camera = import('/lua/simcamera.lua').SimCamera
        local move, follow, wait = Camera.MoveToMarker, Camera.TrackEntities, Camera.WaitFor
        Camera.MoveToMarker = function(self, marker, seconds)
            film.order = { place = marker.position, zoom = marker.zoom, seconds = seconds or 0 }
            move(self, marker, seconds)
        end
        Camera.TrackEntities = function(self, units, zoom, seconds)
            film.order = { unit = units[1], zoom = zoom, seconds = seconds or 0 }
            follow(self, units, zoom, seconds)
        end
        Camera.WaitFor = function(self)
            local asked, since = film.order.seconds, GetGameTick()
            wait(self)
            film.waits = film.waits .. asked .. ' ' .. (GetGameTick() - since) / 10 .. ' '
        end
        return
    end
    local film = rawget(_G, 'osc_film')
    if what == 'waits' then return film.waits end
    local order = film.order
    local unit = order.unit
    local place = order.place or not unit:BeenDestroyed() and unit:GetPosition()
    if place then return place[1], place[2], place[3], order.zoom, unit and true or false end
end
