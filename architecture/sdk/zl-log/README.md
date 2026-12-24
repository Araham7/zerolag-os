# sdk/zl-log/: RT-safe logging

Har process ka ek chhota zl-ring. RT thread sirf binary record likhta hai (format string ka id + args), string banana baad mein background thread karta hai. Ye zl-ring ka `DROP_NEWEST` + reliable reader wala use case hai. (architecture.md ke layout mein ye folder nahi tha.)

Wapas: [architecture/](../../README.md)
