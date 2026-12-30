"""Exercise the route wizard and local Register across app restarts, with no server, build, or real catalogue."""
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace
from unittest.mock import patch

import pytest

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
import route_check as route
import onboard_stages as stages

SEED = b'{"games":[\r\n  {"id":"one","platform":"Dreamcast","title":"One","folder":"One"}\r\n]}\r\n'
GID = "f-routecheckdreamcast"


@pytest.fixture
def run(tmp_path, monkeypatch):
    real = tmp_path / "Base" / "data" / "catalogue.json"
    real.parent.mkdir(parents=True)
    real.write_bytes(SEED)
    disc = tmp_path / "Integrations" / "DreamCast" / "Fixture" / "GameFiles" / "game.gdi"
    disc.parent.mkdir(parents=True)
    disc.touch()
    tool = tmp_path / "Tools" / "PortPipeline"
    tool.mkdir(parents=True)
    settings = {"phangrade_base": str(real.parents[1]),
                "game_monitor": {"phangrade": str(tmp_path), "integrations": str(tmp_path / "Integrations")}}
    (tool / "machines.local.json").write_text(json.dumps(settings), encoding="utf-8")
    monkeypatch.setattr(route.route_left, "RUNS", tool / ".work" / "rr")
    monkeypatch.setattr(route.gm_app, "his_settings", lambda: settings)
    monkeypatch.setattr(route.gm_app, "same_settings", lambda: None)
    monkeypatch.setattr(route.gm_app.App, "start", lambda self, seconds: self)
    r = route.Route(route.args(["--disc", str(disc)]))
    r.setup()
    ctx = SimpleNamespace(project=r.game_dir, name=r.name, tool=tool, disc=r.game_dir / "GameFiles" / disc.name)
    private = r.run / "Base" / "data" / "catalogue.json"
    assert private.read_bytes() == SEED and not private.samefile(real)
    yield r, ctx, private, real
    assert real.read_bytes() == SEED


def monitor(r, ctx, step):
    # Fresh interpreters load the same private settings and persisted wizard record as an app restarted by the fixer.
    env = dict(os.environ, GM_SETTINGS=str(r.app.settings), GM_DATA=str(r.app.data))
    env.pop("GM_READONLY", None)
    subprocess.run([sys.executable, __file__, step, str(ctx.project), str(ctx.disc)], env=env, check=True, timeout=20)


def test_raw_c_register_preserves_wizard_id_for_boot(run):
    r, ctx, private, real = run
    monitor(r, ctx, "onboard")
    (ctx.project / "LOCATIONS.md").touch()
    monitor(r, ctx, "raw")
    register = stages.BY_NAME["register"].adapters["dreamcast"]
    result = register.run(ctx)
    assert Path(result["paths"]["catalogue"]) == private
    assert [g["id"] for g in json.loads(private.read_bytes())["games"]] == ["one", "routecheckdreamcast"]
    assert real.read_bytes() == SEED
    monitor(r, ctx, "boot")
    assert register.run(ctx)["numbers"]["catalogue"] == "there already"


@pytest.mark.parametrize("linked", [False, True])
def test_lost_or_linked_private_copy_never_falls_back_to_real_base(run, linked):
    _, ctx, private, real = run
    private.unlink()
    if linked:
        private.hardlink_to(real)
    with pytest.raises(stages.StageError, match="private route catalogue"):
        stages.BY_NAME["register"].adapters["dreamcast"].run(ctx)


def test_ordinary_registration_still_uses_configured_base(run):
    _, ctx, _, real = run
    ctx.project = ctx.tool / "ordinary"
    other = ctx.project / "Base" / "data" / "catalogue.json"
    other.parent.mkdir(parents=True)
    other.write_bytes(SEED)
    ctx.project = ctx.project / "Integrations" / "DreamCast" / "Fixture"
    assert stages.phangrade_catalogue(ctx) == real


if __name__ == "__main__":
    sys.path.insert(0, str(route.gm_app.APP))
    import server

    step, project, disc = sys.argv[1:]
    if step == "onboard":
        body = dict(con="Dreamcast", folder=project, name=Path(project).name, disc=disc, machine="test")
        with patch.object(server, "launch"):
            assert server.wizard_post("/api/wizard/start", body)["gid"] == GID
    game = server.game_of(GID)
    assert Path(game["dir"]) == Path(project)
    assert game["catalogue"] == (step == "boot")
