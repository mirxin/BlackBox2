package xin.micro.blackbox.server.pm.installer;

import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;

/**
 * Created by Milk on 4/24/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public interface Executor {

    /**
     * 安装/卸载流程中的一步。
     *
     * @param userId 目标虚拟用户；{@code -1} 表示不针对具体用户（例如更新包）。
     * @return 0 表示成功，非 0 会中断后续步骤并直接作为整体结果返回。
     */
    int exec(BPackageSettings ps, InstallOption option, int userId);
}
