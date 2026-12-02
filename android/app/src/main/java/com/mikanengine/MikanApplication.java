package com.mikanengine;

import android.app.Application;
import android.content.Context;
import android.content.pm.*;
import android.os.Build;
import android.util.Base64;
import android.util.Log;
import java.io.File;

/** Runs before ContentProvider/SDK initialization in the normal launch path. */
public final class MikanApplication extends Application {
    @Override protected void attachBaseContext(Context base) {
        super.attachBaseContext(base);
        try {
            PackageManager manager = base.getPackageManager();
            int flags = Build.VERSION.SDK_INT >= 28 ? PackageManager.GET_SIGNING_CERTIFICATES
                                                    : PackageManager.GET_SIGNATURES;
            PackageInfo info = manager.getPackageInfo(base.getPackageName(), flags);
            android.content.pm.Signature[] signers;
            if (Build.VERSION.SDK_INT >= 28) {
                if (info.signingInfo == null) throw new SecurityException("NO_SIGNING_INFO");
                signers = info.signingInfo.getApkContentsSigners();
            } else signers = info.signatures;
            if (signers == null || signers.length != 1) throw new SecurityException("INVALID_SIGNER_COUNT");
            IntegrityCore.verifyCertificate(signers[0].toByteArray(), MikanIntegrityPolicy.SIGNER);
            long version = Build.VERSION.SDK_INT >= 28 ? info.getLongVersionCode()
                                                      : (info.versionCode & 0xffffffffL);
            if (!base.getPackageName().equals(MikanIntegrityPolicy.PACKAGE) ||
                    !Long.toString(version).equals(MikanIntegrityPolicy.VERSION))
                throw new SecurityException("PACKAGE_IDENTITY_MISMATCH");
            ApplicationInfo app = base.getApplicationInfo();
            if (app.splitSourceDirs != null && app.splitSourceDirs.length != 0)
                throw new SecurityException("SPLIT_APKS_NOT_SUPPORTED");
            IntegrityCore.verifyApk(new File(app.sourceDir), new File(app.nativeLibraryDir),
                    MikanIntegrityPolicy.PACKAGE, MikanIntegrityPolicy.VERSION,
                    MikanIntegrityPolicy.ABI, MikanIntegrityPolicy.SIGNER,
                    Base64.decode(MikanIntegrityPolicy.PUBLIC_KEY, Base64.DEFAULT),
                    MikanIntegrityPolicy.KEY_ALGORITHM, MikanIntegrityPolicy.SIGNATURE_ALGORITHM);
            Log.i("MikanIntegrity", "JAVA_VERIFIED");
        } catch (Exception | LinkageError error) {
            Log.e("MikanIntegrity", "INTEGRITY_FAILURE: " + error.getClass().getSimpleName() + ": " + error.getMessage());
            android.os.Process.killProcess(android.os.Process.myPid());
            System.exit(78);
            throw new SecurityException("Integrity failure", error);
        }
    }
}
