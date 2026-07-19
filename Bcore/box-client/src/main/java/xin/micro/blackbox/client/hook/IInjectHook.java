package xin.micro.blackbox.client.hook;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public interface IInjectHook {
    void injectHook();

    // 如果这个方法返回了true 那么injectHook将不会被执行
    boolean isBadEnv();
}
