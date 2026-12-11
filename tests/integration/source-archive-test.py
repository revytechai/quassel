#!/usr/bin/env python3

import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest


ARCHIVER = Path(__file__).resolve().parents[2] / "scripts/make-source-archive.py"


class SourceArchiveTest(unittest.TestCase):
    def git(self, repo, *args):
        command = [
            "git", "-C", str(repo),
            "-c", f"core.hooksPath={os.devnull}",
            "-c", "commit.gpgSign=false",
            "-c", "tag.gpgSign=false",
            "-c", "protocol.file.allow=always",
            "-c", "user.name=Source Archive Test",
            "-c", "user.email=archive-test@example.invalid",
            *map(str, args),
        ]
        return subprocess.check_output(command, stderr=subprocess.STDOUT).strip()

    def init_repo(self, path):
        path.mkdir()
        self.git(path, "init", "--quiet")
        return path

    def commit(self, repo):
        self.git(repo, "add", "--all")
        self.git(repo, "commit", "--quiet", "-m", "Fixture commit")

    def write(self, repo, filename, content):
        (repo / filename).write_text(content, encoding="utf-8")

    def package(self, repo, output, revision="release", check=True):
        return subprocess.run(
            [sys.executable, ARCHIVER, revision, output],
            cwd=repo, capture_output=True, check=check,
        )

    def test_nested_release_uses_recorded_commits(self):
        with tempfile.TemporaryDirectory() as directory:
            scratch = Path(directory)
            nested = self.init_repo(scratch / "nested")
            self.write(nested, "nested.txt", "pinned nested\n")
            self.commit(nested)
            module = self.init_repo(scratch / "module")
            self.write(module, "module.txt", "pinned module\n")
            self.git(module, "submodule", "add", "--quiet", nested, "nested tree")
            self.commit(module)
            root = self.init_repo(scratch / "root")
            self.write(root, ".gitattributes", "ignored.txt export-ignore\nignored-module export-ignore\nversion.txt export-subst\n")
            self.write(root, "release.txt", "pinned root\n")
            self.write(root, "ignored.txt", "omitted\n")
            self.write(root, "version.txt", "$Format:%H$\n")
            (root / "link.txt").symlink_to("release.txt")
            self.git(root, "submodule", "add", "--quiet", module, "module tree")
            self.git(root, "submodule", "add", "--quiet", nested, "ignored-module")
            self.commit(root)
            self.git(root, "tag", "-a", "release", "-m", "Fixture release")
            self.git(root, "submodule", "update", "--init", "--recursive", "--quiet")

            # Give every working tree a different revision, then dirty it.
            module_checkout = root / "module tree"
            nested_checkout = module_checkout / "nested tree"
            for checkout, filename in [(nested_checkout, "nested.txt"), (module_checkout, "module.txt"), (root, "release.txt")]:
                self.write(checkout, filename, "new commit\n")
                self.commit(checkout)
                self.write(checkout, filename, "uncommitted edit\n")
            self.git(root, "submodule", "deinit", "--force", "ignored-module")

            output = scratch / "first" / "quassel-release.tar.xz"
            repeated = scratch / "second" / output.name
            self.package(root, output)
            self.package(root, repeated)
            self.assertEqual(output.read_bytes(), repeated.read_bytes())

            with tarfile.open(output) as archive:
                prefix = "quassel-release/"
                names = archive.getnames()
                self.assertEqual(len(names), len(set(names)))
                self.assertTrue(all(name == prefix.rstrip("/") or name.startswith(prefix) for name in names))
                self.assertNotIn(prefix + "ignored.txt", names)
                self.assertNotIn(prefix + "ignored-module", names)
                self.assertEqual(archive.getmember(prefix + "link.txt").linkname, "release.txt")
                pinned = {
                    "release.txt": b"pinned root\n",
                    "module tree/module.txt": b"pinned module\n",
                    "module tree/nested tree/nested.txt": b"pinned nested\n",
                    "version.txt": self.git(root, "rev-parse", "release^{commit}") + b"\n",
                }
                for path, content in pinned.items():
                    with archive.extractfile(prefix + path) as entry:
                        self.assertEqual(entry.read(), content)

            override = root / ".git" / "info" / "attributes"
            override.write_text("module[ ]tree export-ignore\n", encoding="ascii")
            failure = self.package(root, output, check=False)
            self.assertNotEqual(failure.returncode, 0)
            self.assertIn(b"has local Git archive attributes", failure.stderr)
            self.assertEqual(output.read_bytes(), repeated.read_bytes())
            override.unlink()

            absent_commit = self.git(nested, "rev-parse", "HEAD").decode("ascii")
            self.git(root, "update-index", "--cacheinfo", f"160000,{absent_commit},module tree")
            self.git(root, "commit", "--quiet", "-m", "Missing gitlink object")
            failure = self.package(root, output, revision="HEAD", check=False)
            self.assertNotEqual(failure.returncode, 0)
            self.assertIn(f"module tree is missing recorded commit {absent_commit}".encode(), failure.stderr)
            self.assertEqual(output.read_bytes(), repeated.read_bytes())

            self.git(root, "submodule", "deinit", "--force", "module tree")
            failure = self.package(root, output, check=False)
            self.assertNotEqual(failure.returncode, 0)
            self.assertIn(b"module tree must be initialized", failure.stderr)
            self.assertEqual(output.read_bytes(), repeated.read_bytes())


if __name__ == "__main__":
    unittest.main()
