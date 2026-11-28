import com.android.apksig.ApkVerifier;
import java.io.File;

/** Verifies APK signatures with Google's apksig (same code as apksigner). */
public class VerifyApk {
    public static void main(String[] a) throws Exception {
        ApkVerifier.Result r = new ApkVerifier.Builder(new File(a[0])).setMinCheckedPlatformVersion(21).build().verify();
        System.out.println("verified=" + r.isVerified() + " v1=" + r.isVerifiedUsingV1Scheme()
                + " v2=" + r.isVerifiedUsingV2Scheme());
        for (ApkVerifier.IssueWithParams e : r.getErrors()) System.out.println("ERROR: " + e);
        for (ApkVerifier.Result.V1SchemeSignerInfo s : r.getV1SchemeSigners())
            for (ApkVerifier.IssueWithParams e : s.getErrors()) System.out.println("V1 ERROR: " + e);
        for (ApkVerifier.Result.V2SchemeSignerInfo s : r.getV2SchemeSigners())
            for (ApkVerifier.IssueWithParams e : s.getErrors()) System.out.println("V2 ERROR: " + e);
        if (!r.getSignerCertificates().isEmpty()) {
            byte[] d = java.security.MessageDigest.getInstance("SHA-256").digest(r.getSignerCertificates().get(0).getEncoded());
            StringBuilder sb = new StringBuilder();
            for (byte b : d) sb.append(String.format("%02X", b));
            System.out.println("cert_sha256=" + sb);
        }
        System.exit(r.isVerified() ? 0 : 1);
    }
}
