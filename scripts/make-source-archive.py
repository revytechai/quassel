#!/usr/bin/env python3

import argparse
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile


def git_command(repo, *args):
    return ["git", "-C", str(repo), "-c", f"core.attributesFile={os.devnull}", "-c", "tar.umask=0002", *args]


def git(repo, *args):
    return subprocess.check_output(git_command(repo, *args))


def gitlinks(repo, commit):
    links = {}
    for entry in git(repo, "ls-tree", "-r", "-z", commit).split(b"\0"):
        if entry.startswith(b"160000 "):
            metadata, path = entry.split(b"\t", 1)
            links[os.fsdecode(path)] = metadata.split()[2].decode("ascii")
    return links


def copy_tree(destination, source, prefix, links, *, root):
    included_links = []
    for member in source:
        if not root and member.name == prefix:
            # The parent archive already includes the gitlink directory.
            continue
        path = member.name[len(prefix) + 1 :]
        if member.isdir() and path in links:
            included_links.append(path)
        # Keep the top-level Git commit in the global PAX header.
        member.pax_headers.pop("comment", None)
        if member.isfile():
            with source.extractfile(member) as content:
                destination.addfile(member, content)
        else:
            destination.addfile(member)
    return included_links


def add_tree(destination, repo, commit, prefix, *, root=False):
    attributes = git(repo, "rev-parse", "--path-format=absolute", "--git-path", "info/attributes")
    local_attributes = Path(os.fsdecode(attributes.rstrip(b"\n")))
    if local_attributes.is_file() and local_attributes.stat().st_size:
        raise ValueError(f"{prefix} has local Git archive attributes in {local_attributes}")

    links = gitlinks(repo, commit)
    command = git_command(repo, "archive", "--format=tar", f"--prefix={prefix}/", commit)
    with subprocess.Popen(command, stdout=subprocess.PIPE) as process:
        with process.stdout, tarfile.open(fileobj=process.stdout, mode="r|") as source:
            included_links = copy_tree(destination, source, prefix, links, root=root)
        if process.wait() != 0:
            raise subprocess.CalledProcessError(process.returncode, command)

    for path in included_links:
        submodule = repo / path
        gitlink = links[path]
        if not submodule.is_dir() or not (submodule / ".git").exists():
            raise ValueError(f"{prefix}/{path} must be initialized to archive gitlink {gitlink}")
        try:
            object_type = git(submodule, "cat-file", "-t", gitlink).strip()
        except subprocess.CalledProcessError as exc:
            raise ValueError(f"{prefix}/{path} is missing recorded commit {gitlink}") from exc
        if object_type != b"commit":
            raise ValueError(f"{prefix}/{path} gitlink {gitlink} does not name a commit")
        add_tree(destination, submodule, gitlink, f"{prefix}/{path}")


def main():
    parser = argparse.ArgumentParser(description="Create a source tarball using a Git revision and its recorded submodule commits.")
    parser.add_argument("revision", help="Git commit, branch, or tag to archive")
    parser.add_argument("output", type=Path, help="output .tar.xz path, whose basename determines the archive's top directory")
    args = parser.parse_args()
    suffix = ".tar.xz"
    prefix = args.output.name[: -len(suffix)]
    if not args.output.name.endswith(suffix) or prefix in ("", ".", ".."):
        parser.error("output must be named <archive-directory>.tar.xz")

    try:
        os.environ["GIT_NO_LAZY_FETCH"] = "1"
        os.environ["GIT_NO_REPLACE_OBJECTS"] = "1"
        os.environ["GIT_ATTR_NOSYSTEM"] = "1"
        repo = Path(os.fsdecode(git(Path.cwd(), "rev-parse", "--show-toplevel").rstrip(b"\n")))
        commit = git(repo, "rev-parse", "--verify", "--end-of-options", f"{args.revision}^{{commit}}").strip().decode("ascii")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=args.output.parent) as scratch:
            archive = Path(scratch) / args.output.name
            with tarfile.open(archive, "w:xz", format=tarfile.PAX_FORMAT, pax_headers={"comment": commit}) as destination:
                add_tree(destination, repo, commit, prefix, root=True)
            archive.replace(args.output)
    except (OSError, ValueError, tarfile.TarError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"{parser.prog}: {exc}\n")


if __name__ == "__main__":
    main()
