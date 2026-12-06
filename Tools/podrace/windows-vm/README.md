# Windows release builds on star's VM

The release workflow's Windows job builds on a Windows VM on star when it can. The VM keeps its
build folder between runs, so a release only compiles what changed. When the VM isn't available
(star is off, this service is stopped, or the `win11` VM that shares its disk is running), the
job runs on GitHub's `windows-2025` runner as before.

How it fits together:

- `podrace-vm-runner` runs on star as a user service. Every minute it asks GitHub for jobs
  waiting on the `podrace-vm` label and starts the VM (`win11-desk`) when there is one. It shuts
  the VM down after 3 minutes without a job, but only if it started the VM itself.
- While the VM could run, the service stamps the repo variable `WINDOWS_VM_SEEN` with the time
  once a minute. The workflow's `prepare` job picks the VM only while that stamp is under three
  minutes old.
- Inside the VM, a GitHub Actions runner service (`C:\actions-runner`, label `podrace-vm`, running
  as SYSTEM) takes the job.

## Install the service on star

```sh
install -Dm755 Tools/podrace/windows-vm/podrace-vm-runner ~/.local/bin/podrace-vm-runner
install -Dm644 Tools/podrace/windows-vm/podrace-vm-runner.service ~/.config/systemd/user/podrace-vm-runner.service
systemctl --user daemon-reload
systemctl --user enable --now podrace-vm-runner
journalctl --user -u podrace-vm-runner -f
```

It needs `gh` signed in with admin rights on the repo (to set the variable), access to
`qemu:///system`, and SSH into the VM (`ssh -p 2222 localhost`) to stop the runner before it
shuts the VM down, so the runner can't take a job while Windows shuts down. User lingering (`loginctl enable-linger`) keeps it running without a login.

## Set up the VM

The VM needs:

- Visual Studio 2026 Build Tools with the C++ workload. `pch.h` needs MSVC 19.51 or newer.
- Git for Windows, CMake, the .NET SDK, and PowerShell 7 installed as the MSI, machine-wide. A
  service can't use the Store version.
- OpenSSH Server, with star's key in `C:\ProgramData\ssh\administrators_authorized_keys`, reached
  through the forwarded port: `ssh -p 2222 localhost`.

Then, over SSH:

1. Install Rust for the runner only, so it stays out of your own profile: run `rustup-init.exe -y
   --profile minimal --no-modify-path` with `RUSTUP_HOME=C:\rust\rustup` and
   `CARGO_HOME=C:\rust\cargo`.
2. Unpack the runner into `C:\actions-runner`. Put `RUSTUP_HOME=C:\rust\rustup` and
   `CARGO_HOME=C:\rust\cargo` in its `.env`.
3. Register it with a token from
   `gh api -X POST repos/ellierocks767/podrace/actions/runners/registration-token`:

   ```
   config.cmd --unattended --url https://github.com/ellierocks767/podrace --token TOKEN --name star-vm --labels podrace-vm --work _work --runasservice --windowslogonaccount "NT AUTHORITY\SYSTEM"
   sc.exe config actions.runner.ellierocks767-podrace.star-vm start= auto
   ```

4. Exclude `C:\actions-runner` and `C:\rust` from Defender scanning, for build speed.

Windows reads the hardware clock as local time, so the VM's libvirt clock is
`<clock offset='localtime'>`. With `utc`, the clock is 8 hours off and GitHub rejects the
runner's token.
