import os
from pathlib import Path
import subprocess
import tempfile


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "ci_scope.sh"


def check_scope(repo: Path) -> None:
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=repo, text=True).strip()

    def commit(*parents):
        git("add", "-A")
        args = [arg for parent in parents for arg in ("-p", parent)]
        return git("commit-tree", git("write-tree"), *args, "-m", "test")

    def check(expected, **overrides):
        env = dict(os.environ, GITHUB_EVENT_NAME="pull_request", BASE_SHA=base, HEAD_SHA=head)
        env.update(overrides)
        out = subprocess.check_output(["sh", SCRIPT], cwd=repo, text=True, env=env)
        assert out.strip() == f"readme_only={expected}", out

    git("init", "-q")
    git("config", "user.name", "Rain Test")
    git("config", "user.email", "test@rain.dev")
    readme = repo / "README.md"
    readme.write_text("old")
    base = commit()
    readme.write_text("new")
    head = commit(base)
    git("update-ref", "HEAD", head)
    check("false")
    git("update-ref", "HEAD", commit(base, head))
    check("true")
    check("false", BASE_SHA=head)
    check("false", HEAD_SHA="")
    for event in ("push", "schedule", "workflow_dispatch"):
        check("false", GITHUB_EVENT_NAME=event)
    (repo / "main.c").write_text("int main(void) { return 0; }")
    head = commit(base)
    git("update-ref", "HEAD", commit(base, head))
    check("false")
    (repo / "main.c").unlink()
    readme.rename(repo / "OTHER.md")
    head = commit(base)
    git("update-ref", "HEAD", commit(base, head))
    check("false")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rain-ci-scope-") as tmp:
        check_scope(Path(tmp))
    print("PASS [CI] README-only merge, mismatched parents, non-PR events, mixed edits and renames")
