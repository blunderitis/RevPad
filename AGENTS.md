# RevPad build instructions

Build RevPad with the solution's default output paths. For a Windows x64 Release build, the executable must be `bin\Release64\bin\RevPad.exe`. Always use that location and never redirect the build to another directory to work around a file lock.

If a running RevPad instance prevents the linker from replacing the executable, ask the user to close RevPad. Wait for the user to confirm it is closed, then retry the build at the default path.

## macOS GitHub access for Codex

On the RevPad Mac, double-click `~/Desktop/Start RevPad Codex.command` and select the session to resume. The launcher loads the saved GitHub CLI credential for `blunderitis` into `GH_TOKEN`, verifies the account, and runs `codex resume --no-daemon --yolo` in the RevPad checkout. This uses one terminal. The `--yolo` flag disables Codex approval prompts and sandboxing for that session.

To check access from the resumed session, run `gh api user --jq .login` and `gh api repos/blunderitis/RevPad --jq .permissions`. Check that the login is `blunderitis` and both `push` and `admin` are `true`.

## Git preparation

When the user says `prep git`, `git prepare`, or makes an equivalent request, create a Windows batch file named `update-git.bat` in the repository root. Before preparing the script, review the full repository status, including staged changes, unstaged changes, and all non-ignored untracked files. Unless the user specifies a narrower scope, include every addition, modification, and deletion, including changes made by the user. Stage them from the repository root with `git add -A -- .`, commit them with a message describing the full change set, and push to `origin/main`. Follow any branch, remote, commit message, or scope the user specifies. The script should stop if a Git command fails. Run the prepared batch file immediately as part of the same request unless the user explicitly asks for preparation only. Report the result.

## Sync main after merging pull requests

After merging a PR or a batch of PRs into `main`, always fetch `origin/main` and fast-forward local `main` to it. In the checkout where `main` is active, run `git fetch origin main` followed by `git merge --ff-only origin/main`. Verify that `main` and `origin/main` point to the same commit and that it contains the merged changes. Check and report the working tree status.

Preserve local work and the user's active branch. If local changes or divergent commits prevent the fast-forward, report the blocker without resetting, discarding changes or force-pushing.

## Release numbering and retention

Use the latest published RevPad release as the starting point for each new version. The minor number is always a single digit from 0 to 9. Increment it by one until it reaches 9. After `.9`, increment the major number and reset the minor number to 0. For example, `v1.8` → `v1.9` → `v2.0` → `v2.1`, and `v2.9` → `v3.0`.

Use the same version for the tag, application, installers, update manifest, website, and release notes. For example, `v2.0` uses `2.0` in package names and `2.0.0.0` in four-part version fields.

Record user-facing changes in the Unreleased section of CHANGELOG.md. When preparing a release, rename that section to the exact tag (for example, `## v1.2`), add a fresh Unreleased section above it, and keep earlier entries. On the GitHub release page, wrap the tagged changeset in a Markdown-compatible `<details>` block with `<summary>Changeset</summary>`. Omit the `open` attribute so the changeset starts collapsed. Leave blank lines around the Markdown inside the block and keep draft coordination information outside it. For releases bundling Cppcheck, credit the Cppcheck team in that section and link the exact upstream source revision and the RevPad build script at the release tag.

Keep older published releases available until the replacement passes the GitHub, website and FossHub checks below. Preserve Git tags. When preparing Git with a release, include this sequence in update-git.bat and defer cleanup while any check is pending.

1. Publish the replacement on blunderitis/RevPad and verify the release and its downloadable assets.
2. Update and verify the live website and guides as described below.
3. Prepare a message for the user to send via https://www.fosshub.com/contact.html. Include the release URL and the exact filenames, versioned GitHub download URLs and full SHA-256 digests for the packages listed on FossHub. Currently these are the Windows x64 setup EXE, portable ZIP and MSI, Linux x64 tar.gz and Apple Silicon ZIP. Include the Mac signing status and any changes to requirements.
4. Check https://www.fosshub.com/RevPad.html. Verify that the displayed version and the all-files link point to the replacement. Follow every listed download and compare its filename and SHA-256 with both the listing and the verified GitHub release. Check for links to older releases.
5. Only after all checks pass, remove older published RevPad releases. If FossHub is unreachable, incomplete, out of date or inconsistent, retain the older releases and report the pending checks. On retry, resume verification without republishing.

## Website and documentation for every release

The release coordinator updates GitHub Pages for every published RevPad release. The site lives in the separate `blunderitis/blunderitis.github.io` repository, normally checked out at `../blunderitis.github.io`. If the local folder has a different name, identify it by its Git remote. Use a clean checkout of its latest `main` and preserve unrelated local changes.

1. Once the release is public and the assets are verified, update `revpad/index.html` and the guide under `revpad/docs/` to match the released tag. Update `_data/revpad.json` with the released version, tagged commit and actual GitHub asset names for the Windows x64 installer and portable ZIP, Linux x64 archive and Apple Silicon ZIP. Check the download URLs and checksum examples against those assets. Keep the README (including the direct Windows portable ZIP link) and `docs/guide.md` in the RevPad repository consistent with the release. Check the version labels, installation instructions, platform notes, features, keyboard shortcuts, screenshots, and examples against that tag. Move shipped features out of the unreleased section. Update `sitemap.xml` when pages change.
2. Check the rendered pages, navigation, and links. Commit just the website updates and push them to the Pages repository’s `main`. Wait for deployment, then check https://blunderitis.github.io/revpad/, https://blunderitis.github.io/revpad/docs/ and https://blunderitis.github.io/revpad/docs/install/. Verify their download links against the published assets. Continue with the FossHub checks before removing older releases. Keep the public site on the last published version while the replacement is a draft.
3. On retry, verify the live site first and finish any missing updates without recreating the release. Report the website deployment, public release URL and FossHub verification status together.

## Coordinated Windows, Linux, and macOS releases

The following phrases are release commands. Linux or Windows can coordinate the bump and publication. GitHub Actions packages Windows from the release tag. Linux and Mac can run their parts in parallel once the shared draft exists. Use GitHub state on `blunderitis/RevPad` for the handoff so each session can work from its short command alone.

### Linux or Windows — `start a release bump coordination`

1. Fetch main and tags and check the latest published release and existing drafts. Resume a started bump on retry. For a new bump, apply the release numbering rule above, including the rollover after `.9`. Make sure the intended changes for all three ports are merged into main.
2. Update the app versions, installers, update manifest, and tagged changelog section together. Check the release workflow and packaging scripts for stale hardcoded tags, filenames, or version checks. Commit and push the release preparation to main before tagging. Push one tag at that exact commit. Preserve existing tags on retries.
3. Use a single tag-triggered coordinator job to create the GitHub draft with the tagged changelog notes. In its body add a temporary section headed `Release coordination` with the full tagged commit SHA and the exact expected asset filenames by platform and architecture. This marks the started bump. On retry, reuse the tag and draft, including after a partial upload. Report the draft URL as soon as the other ports can start.
4. Monitor the tag-triggered Windows release job through verification and upload. It builds from the tag using `create-release.bat --package-only` at the default solution output paths. Test the Windows packages, verify their versions, and attach the expected installers and portable ZIPs to the draft. A successful CI job on the exact tag can fulfill this step. Leave the draft open for the other ports.

### Linux or Mac — `do the Linux part of a started release bump` or `do the Mac part of a started release bump`

1. If the user literally says `do the Linux/Mac part of a started release bump`, use the current machine's platform. Find the draft with the `Release coordination` section, fetch its tag, and verify that the tag resolves to the recorded commit. If there is no such draft or more than one candidate, report that rather than guessing a tag. Build in a clean checkout of that commit, preserving any local development work.
2. **Linux:** Build the Release editor and run the Linux regression tests. Package with `tools/BuildLinuxBundle.sh`, extract the archive, check the app version, and exercise the packaged review engine with its bundled Cppcheck. Upload the agreed versioned Linux archive.
3. **Mac:** Build and test the Apple Silicon app on the Mac. Verify the bundled runtime and app version. Use release signing and notarization credentials when available and report the verification results. Package the verified app in the agreed format (currently a ZIP containing `RevPad.app`). If only ad hoc signing is available, upload the verified app as a preview and state in the release notes that it is ad hoc signed and has no Apple notarization.
4. Upload only this platform's expected files to the existing draft, for example with `gh release upload "$tag" "$asset" -R blunderitis/RevPad`. Reuse a verified identical asset on retry. Record the platform result where the coordinator can retrieve it: use a CI run for the tagged SHA, or post a comment on the tagged commit for a local build. Include filenames, SHA-256 digests, test results, and Mac signing status where applicable. Windows follows the same reporting convention. Leave publication to the finalize command.

### Linux or Windows — `finalize the started release bump`

Resolve the same draft and tagged SHA. Compare its asset list with the expected filenames and verify the downloads, versions, digests, platform test results, and Mac distribution signing status against the CI runs or commit comments. If anything is missing or fails verification, keep the draft open and report the specific outstanding item so that port can retry.

Once all ports pass, dispatch publish-release.yml on main with the tag, full verified commit SHA, and a checksums input in sha256sum format covering every asset. This is the single manual publication job: set the release body to the tagged changelog section, removing the temporary coordination section, and publish the draft as latest. Verify the public release and its downloadable assets, complete the website and documentation steps above, then prepare the FossHub update and apply the retention rules above. If publication already succeeded on a previous attempt, verify that release and resume any remaining verification, website, FossHub or retention work.
