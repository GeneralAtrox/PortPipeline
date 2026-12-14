"""Rebuild the Renegade Ops host with the strict XBLA compiler and local guest archive."""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from puzzle_quest_2.rebuild import rebuild


if __name__ == "__main__":
    game = Path(sys.argv[1]).resolve()
    rebuild(game, Path.cwd(), workspace="ro", config=HERE)
