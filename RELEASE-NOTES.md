# Unreleased

**Breaking change.** IPv4 and IPv6 connections now report numeric local and remote addresses by default. The former `--numeric-reverse` flag has been replaced by `--reverse-lookup`. Remove the old flag from command lines and configuration files. To resolve host names, use `--reverse-lookup` or `--reverse-lookup=true` in the desired `local` or `remote` section of the client or server. Forward and reverse IP lookups now use c-ares. A connection with reverse lookup enabled waits for its own result while the event loop continues serving other connections.

The GNU address hints `AI_IDN` and `AI_CANONIDN` have no effect with the c-ares resolver. Pass internationalized names in ASCII (Punycode) form.
