# CyBryd documentation sources

Open `../Documentation/Documentation.html` directly to read the public manual; no server or Node.js is needed.

To regenerate, use Node.js 22 or later:

```sh
cd .CyDocBuild
npm ci
npm run build
npm run check
```

Both commands regenerate the export. Edit `manual/en/` and `manual/fr/`, keeping page IDs, explicit anchors and revisions aligned. Both languages must be complete. Keep working notes under ignored `internal/`, outside the manual.

The included official CyDoc **0.2.0** archive was built from tag `v0.2.0` (`dd4e7dd2e0372871ae4540d6fb4d4508b0be5924`). Its license and upstream guides are included in the archive. The lockfile pins its dependencies. The build verifies the generator version and includes license texts in `DocData/licenses/`.

Distribute the complete `Documentation/` directory. CMake installs it under the CyBryd documentation directory. The authoring workspace is not part of the installed manual.
