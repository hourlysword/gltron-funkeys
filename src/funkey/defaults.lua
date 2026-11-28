-- SPDX-License-Identifier: GPL-2.0-or-later
-- The FunKey S's default settings: over upstream's (config.lua, artpack.lua) and under the player's settings file,
-- so what a fresh install starts with. Built into the program; src/funkey/layer.c runs it, in Lua 4.0 as the game's
-- own scripts are.

-- the screen
settings.width = 240
settings.height = 240
settings.windowMode = 0

-- one human and three computer players, the camera behind the cycle, a view for each human, sound on
settings.ai_player1 = 0
settings.ai_player2 = 1
settings.ai_player3 = 1
settings.ai_player4 = 1
settings.camType = 1
settings.display_type = 3
settings.playEffects = 1
settings.playMusic = 1

-- Two players' views side by side, 120x240 each, player 1 on the left: each view on its player's side of the
-- console (one above the other, 240x120 each, is the other choice in the game's menu, and a PC build's default).
-- The 2D map "small", a quarter of a view's shorter side: 60 pixels square in the top right corner of one view, 30
-- in each of two
settings.split_layout = 1
settings.map_ratio_w = 0.25
settings.map_ratio_h = 0.25

-- Textures sampled at their nearest texel (upstream's switch for software rendering): much cheaper than bilinear
-- filtering, and on the console's own screen the grain it gives the far floor was judged fine.
settings.softwareRendering = 1

-- The cycles' detail for a small screen, a level this port adds to upstream's four: the 431-triangle model for the
-- cycles within 30 units of the camera (the player's own, behind which the camera sits), the 126-triangle one beyond,
-- never the 1,189-triangle one, and every shadow from the 126-triangle model. At 240x240 the cycles look as with
-- upstream's default ("high"), and a frame in play sends 4,900 vertices instead of 11,700.
settings.lod = 4

-- The buttons arrive as keys: Up u, Down d, Left l, Right r, A a, B b, X x, Y y, L m, R n, Start s, Fn k, Menu q.
-- Start, Fn, Menu and X have uses of their own (src/funkey/keys.c). The rest are bound in upstream's way, a table
-- of key codes for each player in settings.keys, in one of two layouts:
--   one player:  Left and Right turn; A boosts (held); L and R glance left and right (held)
--   two players: player 1 turns with Left and Right and boosts with L; player 2 turns with Y and A and boosts with
--                R; nobody glances
-- settings.keys holds the layout in use, settings.funkey_keys both; funkey_use_keys() swaps them when a round needs
-- the other one.
settings.funkey_keys = {
   one = {
      { left = 108, right = 114, glance_left = 109, glance_right = 110, boost = 97 },  -- l r, m n, a
   },
   two = {
      { left = 108, right = 114, glance_left = 0, glance_right = 0, boost = 109 },  -- l r, m
      { left = 121, right = 97, glance_left = 0, glance_right = 0, boost = 110 },   -- y a, n
   },
   loaded = "one"
}

-- A table's fields in a new table (the settings file can't have one table in two places)
function funkey_copy (t)
   local c = { }
   for k, v in t do
      if k ~= "__visited__" then
         c[k] = v
      end
   end
   return c
end

-- The layout "one" or "two" into settings.keys; what was in use goes back into its own layout first, with whatever
-- was rebound in the game's key menu. 1 if it changed the layout, 0 if it was there already.
function funkey_use_keys (layout)
   local keys = settings.funkey_keys
   if keys == nil or keys[layout] == nil or keys.loaded == layout then
      return 0
   end
   if keys[keys.loaded] ~= nil then
      for i = 1, getn(keys[keys.loaded]) do
         keys[keys.loaded][i] = funkey_copy(settings.keys[i])
      end
   end
   for i = 1, getn(keys[layout]) do
      settings.keys[i] = funkey_copy(keys[layout][i])
   end
   keys.loaded = layout
   return 1
end

-- The buttons by key code, by the names the game's key menu shows (scripts/menu_functions.lua). Defined only here,
-- they are also how the game's menus know they are on the console (scripts/menu.lua): the key menu then has the two
-- layouts, and players 3 and 4 can only be computer players or none.
funkey_buttons = {
   [117] = "Up", [100] = "Down", [108] = "Left", [114] = "Right", [97] = "A", [98] = "B", [120] = "X", [121] = "Y",
   [109] = "L", [110] = "R", [115] = "Start", [107] = "Fn", [113] = "Menu"
}

-- Why the key menu cannot bind this button, or nil if it can: the layer keeps Start (pause), Fn (the game's menu),
-- Menu (the FunKey menu) and, with one player, X (the camera) for itself (src/funkey/keys.c).
function funkey_refuse (key)
   if key == 115 or key == 107 or key == 113 or (key == 120 and settings.funkey_keys.loaded ~= "two") then
      return funkey_buttons[key] .. " is reserved"
   end
   return nil
end

settings.keys[1] = funkey_copy(settings.funkey_keys.one[1])
-- no buttons are left for players 2 to 4 outside the two-player layout
for i = 2, 4 do
   settings.keys[i] = { left = 0, right = 0, glance_left = 0, glance_right = 0, boost = 0 }
end
