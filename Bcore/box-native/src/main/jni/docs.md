## process types
main_process (once)
service_process (once)
client_process
|-client_subprocess

## About client_process and client_subprocess

### client_process (included JavaSpace & native)
started and initialized by the service_process
Have vaild JavaSpace(artenv).
| It native part is loaded by JavaSpace.

service --> javaspace --> nativeSpace [vpid]
|javaspace obtains vpid from the service_process
|NativeSpace obtains vpid from the javaspace

### client_subprocess (only native)
Started(fork) by client_process or client_subprocess.
| Some client_subprocess had JavaSpace, we can't control it
It vmproload.so loaded by VM_PRELOAD env variable.
client_process(parentproc) --> client_subprocess(by BOX_VPID) [vpid]

## vmpreload.so
At the beginning, vmpreload determines whether it is a client-subprocess based on BOX_VPID variables

