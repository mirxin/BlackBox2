package xin.micro.blackbox.lsplant;

public interface HookCallback {
    Object onHooked(HookHandle handle, Object receiver, Object[] args) throws Throwable;
}
