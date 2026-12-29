-- For OSC_STAGE_LUA on SCMP_009: every land and air factory of the four factions, three levels
-- each, builds alone, with one helper and with more. 72 cases. Only watches.
local prefixes = {'ue','ua','ur','xs'}
local modes = {'lone','assisted','queued'}
local sites = {}
for z=40,980,20 do
    for x=40,980,20 do
        local h = GetTerrainHeight(x,z)
        local lo,hi = h,h
        for dz=-8,8,8 do
            for dx=-8,8,8 do
                local q=GetTerrainHeight(x+dx,z+dz)
                lo=math.min(lo,q); hi=math.max(hi,q)
            end
        end
        if lo > GetSurfaceHeight(x,z)-0.01 and hi-lo < 1.0 then
            table.insert(sites,{x,h,z})
        end
    end
end
LOG('POSE_CENSUS sites='..table.getn(sites)..' planned=72')
assert(table.getn(sites)>=72,'insufficient dry flat sites')
local cases={}
__pose_mesh_products={}
local function protect(u)
    u:SetCanBeKilled(false)
    u:SetCanTakeDamage(false)
end
for _,prefix in prefixes do
    for domain=1,2 do
        for tier=1,3 do
            for _,mode in modes do
                local index=table.getn(cases)+1
                local p=sites[index]
                local factorybp=prefix..'b0'..tier..'0'..domain
                local productbp
                if domain==1 then
                    productbp=prefix..'l'..({'0105','0208','0309'})[tier]
                else
                    productbp=prefix..'a'..({'0101','0203','0303'})[tier]
                end
                local f=CreateUnitHPR(factorybp,1,p[1],p[2],p[3],0,0,0)
                assert(f,'factory not created '..factorybp)
                protect(f)
                local c={id=index,f=f,bp=productbp,mode=mode,products={},
                    samples=0,maxBoneDelta=0,minGround=100000,maxGround=-100000,
                    completed=0,starts=0,assist=nil,lateDelta=0,badSamples=0,
                    lateBad=0,belowGround=0}
                table.insert(cases,c)
                local original=f.OnStartBuild
                f.OnStartBuild=function(self,u,order)
                    protect(u)
                    c.starts=c.starts+1
                    table.insert(c.products,{unit=u,done=false,samples=0})
                    table.insert(__pose_mesh_products,u:GetEntityId())
                    original(self,u,order)
                end
                if mode=='assisted' then
                    c.assist=CreateUnitHPR(prefix..'l0309',1,p[1]+7,
                        GetTerrainHeight(p[1]+7,p[3]),p[3],0,0,0)
                    protect(c.assist)
                end
                LOG(string.format('POSE_CASE id=%d factory=%s product=%s mode=%s site=%.2f,%.2f,%.2f',
                    index,factorybp,productbp,mode,p[1],p[2],p[3]))
            end
        end
    end
end
assert(table.getn(cases)==72,'population mismatch')
ForkThread(function()
    local brain=cases[1].f:GetAIBrain()
    WaitTicks(10)
    for _,c in cases do
        IssueBuildFactory({c.f},c.bp,c.mode=='queued' and 3 or 1)
        if c.assist then IssueGuard({c.assist},c.f) end
    end
    -- Long enough for the slowest, which begins its third engineer at tick 2088 and needs 350
    -- more.
    for tick=1,3000 do
        brain:GiveResource('MASS',1000000)
        brain:GiveResource('ENERGY',1000000)
        WaitTicks(1)
        for _,c in cases do
            for _,record in c.products do
                local u=record.unit
                if not u.Dead then
                    local p=u:GetPosition()
                    local fraction=u:GetFractionComplete()
                    if fraction<1 then
                        local bone=c.f:GetPosition(c.f:GetBlueprint().Display.BuildAttachBone or 0)
                        local dx,dy,dz=p[1]-bone[1],p[2]-bone[2],p[3]-bone[3]
                        local delta=math.sqrt(dx*dx+dy*dy+dz*dz)
                        local ground=p[2]-GetTerrainHeight(p[1],p[3])
                        c.samples=c.samples+1; record.samples=record.samples+1
                        c.maxBoneDelta=math.max(c.maxBoneDelta,delta)
                        c.minGround=math.min(c.minGround,ground)
                        c.maxGround=math.max(c.maxGround,ground)
                        if delta>0.1 then c.badSamples=c.badSamples+1 end
                        if ground < -0.05 then c.belowGround=c.belowGround+1 end
                        if record.samples>3 then
                            c.lateDelta=math.max(c.lateDelta,delta)
                            if delta>0.1 then c.lateBad=c.lateBad+1 end
                        end
                        if delta>0.1 and record.samples<=3 then
                            LOG(string.format('POSE_DETAIL id=%d tick=%d product=%d fraction=%.4f delta=%.5f p=%.5f,%.5f,%.5f bone=%.5f,%.5f,%.5f',
                                c.id,GetGameTick(),u:GetEntityId(),fraction,delta,p[1],p[2],p[3],bone[1],bone[2],bone[3]))
                        end
                    elseif not record.done then
                        record.done=true; c.completed=c.completed+1
                        LOG(string.format('POSE_COMPLETE id=%d tick=%d product=%d samples=%d ground=%.5f',
                            c.id,GetGameTick(),u:GetEntityId(),record.samples,p[2]-GetTerrainHeight(p[1],p[3])))
                    end
                end
            end
        end
    end
    local passed=true
    local complete=0
    for _,c in cases do
        LOG(string.format('POSE_RESULT id=%d factory=%s product=%s mode=%s starts=%d completed=%d samples=%d maxBoneDelta=%.5f minGround=%.5f maxGround=%.5f badSamples=%d lateBad=%d lateDelta=%.5f belowGround=%d',
            c.id,c.f.UnitId,c.bp,c.mode,c.starts,c.completed,c.samples,c.maxBoneDelta,c.minGround,c.maxGround,c.badSamples,c.lateBad,c.lateDelta,c.belowGround))
    end
    for _,c in cases do
        local expected=c.mode=='queued' and 3 or 1
        complete=complete+c.completed
        if c.starts~=expected or c.completed~=expected or c.samples==0 or c.lateBad>0 then
            passed=false
        end
    end
    rawset(_G,'__pose_pass',passed and complete==120)
    LOG('POSE_CENSUS_DONE cases='..table.getn(cases))
end)
