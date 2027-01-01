#!/bin/sh
# Print the signed download link for a public ci.android.com artifact.
# usage: ci-url.sh BUILD TARGET ARTIFACT
curl -sfL -m 30 "https://ci.android.com/builds/submitted/$1/$2/latest/view/$3" |
    grep -oE '"artifactUrl":"[^"]+"' | head -1 | cut -d'"' -f4 | sed 's/\\u0026/\&/g'
