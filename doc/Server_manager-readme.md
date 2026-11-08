```mermaid
graph LR

    A[BlackBox]
    A --> B[Virtual Service<br>主线程中]
    A-->C
    
    B --> B1[PackageManagerSvc]
    B --> B2[NotificationManagerSvc]
    B --> B3[More...]

    C[VirtualClient<br>在虚拟应用中]-->D
    C-->D2
    C-->D3

    D[HookMgr]
    D2[ActivityMgr]
    D2[StorageMgr]
    D3[More...]

```
