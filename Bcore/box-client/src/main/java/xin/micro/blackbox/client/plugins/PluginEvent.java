package xin.micro.blackbox.client.plugins;

/**
 * 插件事件。参数约定（{@code onEvent(PluginEvent, Object...)} 的 {@code args}）：
 *
 * <ul>
 *   <li>{@link #ON_CLIENT_INIT}：args[0] = {@code ClientConfig}</li>
 *   <li>{@link #ON_CLIENT_BIND_APPLICATION}：args[0] = packageName，args[1] = processName</li>
 *   <li>{@link #AFTER_APPLICATION_CREATE}：args[0] = packageName，args[1] = processName，
 *       args[2] = guest 的 {@link android.app.Application}（尚未 onCreate 之后可能仍为 null）。
 *       插件要 hook 访客 APK 里的类时必须用 {@code application.getClassLoader()}，
 *       插件自己的 {@code Class.forName} 看不到访客的类。</li>
 *   <li>{@link #ON_PREPARE_PROXY}：args[0] = 代理 Class，args[1] = 被代理的真实 Class</li>
 * </ul>
 */
public enum PluginEvent {
    ON_CLIENT_INIT, // 1st
    ON_CLIENT_BIND_APPLICATION, // 2nd
    AFTER_APPLICATION_CREATE, // 3rd
    ON_PREPARE_PROXY
}