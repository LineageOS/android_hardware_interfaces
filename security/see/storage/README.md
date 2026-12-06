# Secure Storage AIDL Interfaces

## Overview

The Secure Storage HAL allows Trusted Applet clients to store and access
encrypted data needed for the app's functionality. The HAL defines properties
backing storage can provide and allows clients to specify the minimum set of
guarantees required for their use case. This way, Secure Storage implementations
can provide access to storage that meets or exceeds client requirements.

## Simple Example

First, define the filesystem properties that our use case requires. These allow
the Secure Storage implementation to pick which filesystem to use for our
session.

```rust
const REQUIREMENTS: &'static Filesystem = &Filesystem {
    integrity: FileIntegrity::TAMPER_DETECT,
    availability: FileAvailability::AFTER_USERDATA,
    persistent: false,
};
```

Open a new session using the defined requirements. The Secure Storage
implementation will save any changes made through the session, so we can later
commit them as a group.

```rust
let storage_service = RpcSession::new()
        .setup_trusty_client(c"com.android.hardware.security.see.storage")?;
let session = storage_service.startSession(REQUIREMENTS)?;
```

Open the file "my_secret_file.txt". `openFile` returns an `IFile` interface
object, which we then can use to access the file. (Read, write, rename, etc.)

```rust
let file = session.openFile("my_secret_file.txt", &OpenOptions{
    create_mode: CreationMode::NO_CREATE,
    access_mode: FileMode::READ_WRITE,
    truncate_on_open:false,
})?;
```

Read bytes [0, 256) from "my_secret_file.txt".

```rust
let old_secret: Vec<u8> = file.read(256, 0)?;
```

Calculate a new_secret, write it to the file, and truncate the file to the
length of the written new_secret.

```rust
let new_secret = frobulate(old_secret); let
bytes_written = file.write(0, &*new_secret)?; file.setSize(bytes_written);
```

Commit all the active changes from this session to the underlying filesystem.
After the call, the session will still be live and ready to make subsequent
changes and any `IFile`s opened by this session will still be valid. We could
also call `abandonChanges` here if we wanted to abandon all the changes we've
made instead.

```rust
session.commitChanges();
```

For some more complex use-cases, see the
[Trusty Secure Storage Unittest](trusty/user/app/storage/test/storage-unittest-aidl/unittests/mod.rs).

## Reference Implementation

The Trusty reference implementation is located [here](trusty/user/app/storage).
See [the porting guide](trusty/user/app/storage/doc/porting_guide.md) for
information on how to port the reference to non-Trusty platforms.
