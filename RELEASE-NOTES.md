# Unreleased

**Breaking change.** IPv4 and IPv6 connections now report numeric local and remote addresses by default. The former `--numeric-reverse` flag has been replaced by `--reverse-lookup`. Remove the old flag from command lines and configuration files. To resolve host names, use `--reverse-lookup` or `--reverse-lookup=true` in the desired `local` or `remote` section of the client or server. Lookup runs synchronously on the event loop.
