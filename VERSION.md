# Version

Current version: **0.3.0-java-dev** (Java port in progress -- see the port plan for phase status; not yet feature-complete with the retired C++ app)

## Where the version is coded

- `gradle.properties` (`projectVersion`) -- the single source of truth. Overridable at build time with `-PprojectVersion=<version>` (used by CI release builds, driven by the git tag).
- `build.gradle` reads it into `version`, which the `application`/`org.beryx.runtime` plugins use for the jar, distribution, and runtime-image filenames.

## To bump the version

1. Update `projectVersion` in `gradle.properties`.
2. Update the "Current version" line at the top of this file.
3. Tagged releases derive the release version from the git tag instead, so the `gradle.properties` value only matters for local/dev builds and as the fallback source of truth.
