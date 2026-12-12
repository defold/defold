# Docker

The Defold builder uses Ubuntu 24.04 and Clang, matching the Linux CI environment.

Currently supported platforms:

* Linux x86_64
* Linux arm64

# Installation

* [Install Docker](https://docs.docker.com/get-started/get-docker/).
* Build the container

```sh
  defold$ ./scripts/docker/build.sh
```

The script builds `builder/ubuntu:24.04` for x86_64 and arm64 and also tags it as
`builder/ubuntu:latest`. Rebuild the image before using `run.sh` after an Ubuntu upgrade.
For x86_64 only, set `NO_ARM64`.

```sh
  defold$ NO_ARM64=1 ./scripts/docker/build.sh
```

# Run

* Run the container (with or without path specified)

```sh
  defold$ ./scripts/docker/run.sh [./path/to/folder]
```

and it will mount that folder into the container, and you can start typing right away. If you want run Docker container for platform other than host platform - pass variable `DM_DOCKER_BUILD_PLATFORM`

```sh
  defold$ DM_DOCKER_BUILD_PLATFORM=linux/amd64 ./scripts/docker/run.sh [./path/to/folder]
```

Possible values: `linux/amd64`, `linux/arm64`.

# FAQ

## How do I get another prompt into the running container?

* Run the debug script

```sh
  defold$ ./scripts/docker/debug.sh
```
