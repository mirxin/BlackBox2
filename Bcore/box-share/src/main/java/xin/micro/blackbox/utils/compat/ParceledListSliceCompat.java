package xin.micro.blackbox.utils.compat;

import java.lang.reflect.Method;
import java.util.List;

import mirror.android.content.pm.ParceledListSlice;
import mirror.android.content.pm.ParceledListSliceJBMR2;

/**
 * @author Lody
 *
 */
public class ParceledListSliceCompat {

	public static boolean isReturnParceledListSlice(Method method) {
		return method != null && method.getReturnType() == ParceledListSlice.TYPE;
	}

	/** {@code type} 是否就是 {@code ParceledListSlice}（返回值编码时用来补切片）。 */
	public static boolean isParceledListSliceType(Class<?> type) {
		return type != null && type == ParceledListSlice.TYPE;
	}

	public static boolean isParceledListSlice(Object obj) {
		return obj != null && obj.getClass() == ParceledListSlice.TYPE;
	}

	/**
	 * 取出 {@code ParceledListSlice} 内部真正的 List。
	 *
	 * <p>AIDL 里以 {@code ParceledListSlice} 传递的集合（例如
	 * {@code INotificationManager#createNotificationChannels}）在进程内动态代理下不会被重新
	 * 打包，代理方法拿到的就是切片对象本身；要遍历里面的元素必须走 {@code getList()}，
	 * 否则 {@code arg instanceof List} 永远为 false，参数被静默忽略。</p>
	 *
	 * @return 切片内的 List；{@code obj} 不是切片或取不到时返回 {@code null}
	 */
	public static List<?> getList(Object obj) {
		if (!isParceledListSlice(obj) || ParceledListSlice.getList == null) {
			return null;
		}
		try {
			return ParceledListSlice.getList.call(obj);
		} catch (Throwable t) {
			return null;
		}
	}

	public static Object create(List list) {
		if (ParceledListSliceJBMR2.ctor != null) {
			return ParceledListSliceJBMR2.ctor.newInstance(list);
		} else {
			Object slice = ParceledListSlice.ctor.newInstance();
			for (Object item : list) {
				ParceledListSlice.append.call(slice, item);
			}
			ParceledListSlice.setLastSlice.call(slice, true);
			return slice;
		}
	}

}
