# Tests under Windows Server 2022

One directory for each test, with its workflow in `.github/workflows`. A push only
starts the tests whose directory or workflow has changed. Take the last version of
this branch before you push, and only change the directory of your test.

| Directory | Test |
|---|---|
| `build` | compiles the branches of `build/refs.txt`, nothing is kept |
