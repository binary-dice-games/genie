"""Sounds that are over soon. They need no object of their own: a weapon is gone when one hears it hit.
What is heard often differs a little in pitch each time, or it sounds like a machine."""
import random
import genie

NEAR, FAR = 120.0, 340.0            # from the middle of the picture: as loud as it is, and silent
APART = 0.05                        # seconds: equal sounds at the same moment would only be one that is too loud

last = {}                           # name: when it was heard


def soon(name):
    """Whether the same sound has just begun; if not, it begins now."""
    now = genie.time.time
    if 0 <= now - last.get(name, -1.0) < APART:
        return True
    last[name] = now
    return False


def play(name, volume=0.5):
    """Heard alike wherever the heroes are."""
    if not soon(name):
        genie.audio.play_sound('audio/sfx/' + name + '.wav', volume)


def play_at(thing, name, volume=0.7, pitch=1.0):
    """Heard from where a thing is now."""
    if not soon(name):
        here = thing.pose.position
        genie.audio.play_sound_at('audio/sfx/' + name + '.wav', here.x, here.y, volume=volume,
                                  pitch=pitch * random.uniform(0.9, 1.1), min_distance=NEAR, max_distance=FAR)
