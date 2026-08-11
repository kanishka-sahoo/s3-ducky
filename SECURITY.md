# Security

Security fixes are made on the default branch. Old commits, modified builds,
and unofficial binaries are not supported while the firmware is pre-release.

## Report a problem privately

Please do not put vulnerability details or proof-of-concept payloads in a public
issue. Use GitHub's private vulnerability reporting for this repository. If it
is unavailable, contact a maintainer through the address on their GitHub
profile and ask for a private channel.

A useful report includes:

- the affected version or commit and the board revision;
- what an attacker needs to trigger the problem;
- the practical impact;
- the smallest reliable reproduction you can provide;
- any mitigation you have already tried;
- whether anyone else has received the report.

We will acknowledge the report, investigate it, and keep you updated when there
is something useful to share. Please give us time to ship a fix before
publishing details.

Memory corruption, unexpected HID input, payloads running without the required
button press, unsafe mode changes, filesystem corruption, and security-relevant
USB protocol bugs are in scope. Ordinary bugs and feature requests can use the
public issue tracker as long as they contain no sensitive information.

Test only hardware and computers you own or are allowed to test. Stop if the
work could damage a system or expose someone else's data.
