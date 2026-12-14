-- The launcher supplies a local Balance table. Standalone defaults are retail.
local pct = Balance or {encounters=100, xp=100, gold=100, player=100, enemy=100, spirit=100}

local function scale(amount, percent)
    if amount <= 0 then return amount end
    return math.max(1, (amount * percent + 50) // 100)
end

-- Encode the field roll coefficient as a positive binary32 in [0.125, 1].
-- Only this threshold changes. The game still chooses the zone, group and RNG draw.
local rate = pct.encounters
local exponent = 127
while rate < 200 do
    exponent = exponent - 1
    rate = rate * 2
end
Design.field.chance = (exponent << 23) + ((rate - 200) * 0x800000 + 100) // 200

if pct.player ~= 100 or pct.enemy ~= 100 then
    Hooks.on("damage", function(ctx)
        ctx.amount = scale(ctx.amount, ctx.attacker < 4 and pct.player or pct.enemy)
    end)
end

if pct.xp ~= 100 or pct.gold ~= 100 then
    Hooks.on("victory", function(ctx)
        if ctx.phase == 2 then
            ctx.xp = scale(ctx.xp, pct.xp)
            ctx.gold = scale(ctx.gold, pct.gold)
        end
    end)
end

if pct.spirit ~= 100 then
    Hooks.on("round_sp", function(ctx)
        local gain = ctx.current - ctx.before
        if gain > 0 then
            ctx.current = math.min(ctx.limit, ctx.before + scale(gain, pct.spirit))
            ctx.available = ctx.current
        end
    end)
end
