#!/usr/bin/env bash
# Run from platform/jvm. Retry dependency resolution once, never assertion failures.
set -euo pipefail

log=$(mktemp)
trap 'rm -f -- "$log"' EXIT
if bash ../android/gradlew -p . test --no-daemon 2>&1 | tee "$log"; then
    exit 0
fi
# Gradle may report a missing plugin before it reaches classpath resolution.
if grep -Fq "Plugin [id: 'org.jetbrains.kotlin.jvm'" "$log" &&
    grep -Fq 'could not resolve plugin artifact' "$log"; then
    :
elif grep -Eq 'Could not resolve all (artifacts|files) for configuration' "$log" &&
    grep -Eq 'Could not find org\.jetbrains\.kotlin:(kotlin-gradle-plugins-bom|kotlin-gradle-plugin):|status code (429|50[0234])|Read timed out|Connection reset' "$log"; then
    :
else
    exit 1
fi
# Missing metadata can be cached even after the repository recovers.
echo 'Dependency resolution failed; retrying once with refreshed metadata.' >&2
sleep 10
bash ../android/gradlew -p . test --no-daemon --refresh-dependencies
