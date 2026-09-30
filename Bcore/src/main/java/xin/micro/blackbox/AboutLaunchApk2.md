launchApk(core)
getLaunchIntentForPackage(core|BPackageManager)->BPackageManagerService(service)
->:ComponentResolver.queryServices 
->:ComponentResolver:ServiceIntentResolver(private class extend IntentResolver)
->ServiceIntentResolver.queryIntent -> it's super IntentResolver

Object finalList
buildResolveList(<-finalList) -> finalList
return finalList
<-<-
\\
(core)
got null | valid List<ResolveInfo> -> ris
solve -> final intent
return intent
\\

BActivityManager().startActivity([intent],userId) (core)
->BActivityManagerService(service)->
[->getOrCreateSpaceLocked<-]
->UserSpace.ActivityStack.startActivityLocked([intent])
->...

Then -> NewProcess was created(:p0)
doAttachBaseContext (:p0) ->
HookManager Init
ActivityManagerStub(hooks) ->
BActivityManager-> initProcess(BActivityManager)
->...->initProcess(BClient)


