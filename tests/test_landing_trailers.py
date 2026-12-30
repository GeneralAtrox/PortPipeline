"""Exercise both landing gates against real Git trees, ranges and merge ancestry."""
import subprocess

import pytest

from tools import asan_landing as asan, route_landing as route


DC = "ASan: dreamcast tree {tree}: plant caught; tc_menu 0 errors; ps2_menu 0 errors; spawn_menu 0 errors"
SAT = "ASan: saturn tree {tree}: plant caught; robopit_route 0 errors"
ROUTE = "Route: dreamcast tree {tree}: Onboard pass; Raw C (translate and judge) pass; Boot to main menu pass"
SHARED = "port/base/shared.h"
DC_FILE = "port/sdk/render.c"
SAT_FILE = "port/saturn/draw.cpp"
BAD_ASAN = "ASan: standalone fixtures only"
BAD_ROUTE = "Route: not run here"


class History:
    def __init__(self, root):
        self.root = root
        self.git("init", "-q")
        self.base = self.commit()

    def git(self, *args):
        return subprocess.check_output(
            ["git", "-c", "user.name=Fixture", "-c", "user.email=test@example.invalid", *args],
            cwd=self.root, text=True).strip()

    def commit(self, *lines, path=None, parents=None):
        if path:
            f = self.root / path
            f.parent.mkdir(parents=True, exist_ok=True)
            with f.open("a", encoding="utf-8") as out:
                out.write("change\n")
            self.git("add", path)
        tree = self.git("write-tree")
        if parents is None:
            parents = [self.head] if hasattr(self, "head") else []
        args = [arg for p in parents for arg in ("-p", p)]
        body = "\n".join(lines).format(tree=tree[:12])
        self.head = self.git("commit-tree", tree, *args, "-m", "fixture\n\n" + body)
        self.git("update-ref", "HEAD", self.head)
        return self.head

    def errors(self, gate, tip="HEAD"):
        return gate.problems(f"{self.base}..{tip}", self.root)


@pytest.fixture
def repo(tmp_path):
    return History(tmp_path)


@pytest.fixture(params=[(asan, BAD_ASAN, DC, "not an ASan line"), (route, BAD_ROUTE, ROUTE, "unreadable Route: line")],
                ids=["asan", "route"])
def case(request):
    return request.param


@pytest.mark.parametrize("path", [None, "docs/notes.md", DC_FILE])
def test_tip_malformed_even_with_same_commit_proof(repo, case, path):
    gate, note, proof, reason = case
    sha = repo.commit(note, proof, SAT, path=path)
    assert any(reason in e and sha[:12] in e for e in repo.errors(gate))


def test_changes_after_proof_and_strict_range_end(repo, case):
    gate, note, proof, reason = case
    repo.commit(proof, path=DC_FILE)
    assert repo.errors(gate) == []
    bad = repo.commit(note, path=DC_FILE)
    missing = repo.commit(path=DC_FILE)
    repo.commit("unrelated")
    errors = repo.errors(gate)
    assert any(reason in e and bad[:12] in e for e in errors)
    assert any("and no " in e and missing[:12] in e for e in errors)
    repo.commit(proof)
    assert repo.errors(gate) == []
    assert repo.errors(gate, missing) == errors


def test_na_is_local_and_cannot_excuse_a_bad_line(repo, case):
    gate, note, proof, reason = case
    na = gate.TRAILER + " n/a comment"
    sha = repo.commit(na, note, path=DC_FILE)
    repo.commit(na, path=DC_FILE)
    errors = repo.errors(gate)
    assert len(errors) == 1 and sha[:12] in errors[0] and reason in errors[0]
    repo.commit(proof)
    assert repo.errors(gate) == []


@pytest.mark.parametrize("path", [None, "docs/only.md", SHARED, SAT_FILE])
def test_partial_proof_never_clears_saturn_or_unscoped_note(repo, path):
    sha = repo.commit(BAD_ASAN, path=path)
    repo.commit(DC, ROUTE)
    errors = repo.errors(asan)
    assert any(sha[:12] in e and "not an ASan line" in e for e in errors)
    if path == SHARED:
        assert any("covers saturn" in e for e in errors)
    repo.commit(SAT)
    assert repo.errors(asan) == []


def test_ungated_notes_need_all_proofs_of_their_own_kind(repo):
    repo.commit(BAD_ASAN, BAD_ROUTE, path="docs/a.md")
    repo.commit(SAT, DC)
    assert repo.errors(asan) == []
    assert len(repo.errors(route)) == 1
    repo.commit(ROUTE.replace("main menu pass", "main menu edge dc-no-drawing"))
    assert repo.errors(route) == []


def test_wrong_console_route_cannot_supersede(repo):
    old = repo.commit(BAD_ROUTE, path=DC_FILE)
    repo.commit(ROUTE.replace("dreamcast", "saturn"))
    assert any(old[:12] in e and "unreadable" in e for e in repo.errors(route))
    repo.commit(ROUTE)
    assert repo.errors(route) == []


def test_mixed_valid_and_invalid_lines_cannot_prove_earlier_commit(repo, case):
    gate, note, proof, reason = case
    old = repo.commit(note, path=DC_FILE)
    repo.commit(proof, note)
    assert any(reason in e and old[:12] in e for e in repo.errors(gate))


def test_proof_on_sibling_or_merge_does_not_count(repo, case):
    gate, note, proof, reason = case
    sibling = repo.commit(proof)
    bad = repo.commit(note, path=DC_FILE, parents=[repo.base])
    repo.commit(proof, parents=[bad, sibling])
    assert any(reason in e and bad[:12] in e for e in repo.errors(gate))
    repo.commit(proof)
    assert repo.errors(gate) == []


def test_malformed_merge_tip_is_refused(repo, case):
    gate, note, proof, reason = case
    first = repo.commit(proof)
    second = repo.commit("second", parents=[repo.base])
    repo.commit(note, parents=[first, second])
    assert any(reason in e for e in repo.errors(gate))


@pytest.mark.parametrize("gate,invalid", [
    (asan, DC.replace("{tree}", "123456789abc")),
    (asan, DC.split("; spawn")[0]),
    (asan, DC.replace("0 errors", "1 errors")),
    (asan, "ASan: n/a"),
    (route, ROUTE.replace("{tree}", "123456789abc")),
    (route, ROUTE.replace("Onboard pass", "Onboard fault")),
    (route, ROUTE.replace("main menu pass", "main menu unfinished")),
    (route, "Route: n/a"),
])
def test_invalid_proof_does_not_propagate(repo, gate, invalid):
    old = repo.commit(BAD_ASAN, BAD_ROUTE, path=DC_FILE)
    new = repo.commit(invalid)
    errors = repo.errors(gate)
    assert any(old[:12] in e and "and no " not in e for e in errors)
    assert any(new[:12] in e for e in errors)


def test_kit_line_requires_complete_batch_containing_change(repo):
    old = repo.commit(BAD_ASAN, path=DC_FILE)

    def run(game, rev):
        return f"ASan: dreamcast {game} on {rev[:12]}: plant caught; {game}_replay 0 errors"

    repo.commit(run("tc", old), run("ps2", old), run("spawn", repo.base))
    repo.commit(run("spawn", old))
    assert any("not an ASan line" in e for e in repo.errors(asan))
    repo.commit(*(run(game, old) for game in asan.CORE["dreamcast"]))
    assert repo.errors(asan) == []


def test_both_gates_via_merge_check(repo):
    from tools import merge_check

    repo.commit(BAD_ASAN, BAD_ROUTE, path=SHARED)
    assert len(merge_check.landing(repo.root, repo.base)) == 4
    repo.commit(DC, SAT, ROUTE)
    assert merge_check.landing(repo.root, repo.base) == []
