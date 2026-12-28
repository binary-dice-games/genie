"""What the menu and the game scene tell each other. A module's variables
outlive a scene, so this is how the choice made in the menu reaches the game."""

PORT = 27015

mode = 'local'      # 'local', 'host' or 'join'
notice = ''         # why the player is back in the menu; the menu shows it once
