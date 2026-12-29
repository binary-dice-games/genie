"""What the menu and the game scene tell each other. A module's variables
outlive a scene, so this is how the choice made in the menu reaches the game."""

PORT = 27015

mode = 'local'      # 'local', 'cpu', 'host' or 'join'
colour = 'white'    # what the player moves against the computer
level = 'Normal'    # how hard the computer thinks: a key of computer.LEVELS
notice = ''         # why the player is back in the menu; the menu shows it once
