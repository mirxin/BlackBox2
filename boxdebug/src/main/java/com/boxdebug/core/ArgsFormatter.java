package com.boxdebug.core;

/**
 * Hook 参数显示规则：基本类型和 String 显示真实值，其他对象一律显示 Object?。
 * 这样可以避免在 Hook 回调里调用任意对象的 toString()，也避免日志过长。
 */
public final class ArgsFormatter {

    private static final int MAX_STRING_LENGTH = 80;

    private ArgsFormatter() {
    }

    public static String format(Object[] args) {
        if (args == null || args.length == 0) {
            return "(无参数)";
        }
        StringBuilder builder = new StringBuilder();
        for (int i = 0; i < args.length; i++) {
            if (i > 0) {
                builder.append(", ");
            }
            builder.append(formatOne(args[i]));
        }
        return builder.toString();
    }

    private static String formatOne(Object arg) {
        if (arg == null) {
            return "null";
        }
        if (arg instanceof String) {
            String value = (String) arg;
            if (value.length() > MAX_STRING_LENGTH) {
                value = value.substring(0, MAX_STRING_LENGTH) + "...";
            }
            return '"' + value + '"';
        }
        if (arg instanceof Character) {
            return "'" + arg + "'";
        }
        if (arg instanceof Boolean || arg instanceof Number) {
            return String.valueOf(arg);
        }
        return "Object?";
    }
}
