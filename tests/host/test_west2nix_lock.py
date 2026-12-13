# SPDX-License-Identifier: GPL-3.0-or-later
"""west2nix.toml against west.yml. default.nix builds the release from west2nix.toml, not from west.yml, so a pin
moved in west.yml only must not stay unnoticed: every project both files name has the same url and revision. The
projects that Zephyr's own west.yml imports are in west2nix.toml only (their revisions come from the pinned
Zephyr), and are not compared."""

import tomllib

import pytest
import yaml

from conftest import REPO


def manifest_projects():
    manifest = yaml.safe_load((REPO / "west.yml").read_text())["manifest"]
    bases = {remote["name"]: remote["url-base"] for remote in manifest["remotes"]}
    return {
        project["name"]: (f"{bases[project['remote']]}/{project.get('repo-path', project['name'])}",
                          project["revision"])
        for project in manifest["projects"]
    }


def locked_projects():
    lock = tomllib.loads((REPO / "west2nix.toml").read_text())["manifest"]["projects"]
    return {project["name"]: (project["url"], project["revision"]) for project in lock}


def test_the_lock_names_the_projects_of_the_manifest():
    assert set(manifest_projects()) <= set(locked_projects())


@pytest.mark.parametrize("name", sorted(manifest_projects()))
def test_a_project_has_the_url_and_revision_of_west_yml_in_west2nix_toml(name):
    assert locked_projects()[name] == manifest_projects()[name], "run west2nix after a change of west.yml"
