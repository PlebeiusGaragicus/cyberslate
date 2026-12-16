//! Process hardening for cyberslate-vault:
//! - Redacted panic hook that aborts immediately without printing secrets or stack values.
//! - Restrictive umask (0077) so no created file is ever group/world readable.
//! - On Linux: PR_SET_DUMPABLE=0 (blocks Amazon's /usr/bin/system_crash_handler pipe),
//!   PR_SET_NO_NEW_PRIVS=1, RLIMIT_CORE=0, and best-effort mlockall().

pub fn harden_process() {
    // Abort on any panic without printing payload text (which could contain secret strings).
    std::panic::set_hook(Box::new(|_| {
        let _ = std::io::Write::write_all(&mut std::io::stderr(), b"vault: fatal error\n");
        std::process::abort();
    }));

    #[cfg(unix)]
    unsafe {
        libc::umask(0o077);
        let zero = libc::rlimit {
            rlim_cur: 0,
            rlim_max: 0,
        };
        let _ = libc::setrlimit(libc::RLIMIT_CORE, &zero);
    }

    #[cfg(target_os = "linux")]
    unsafe {
        // Prevent kernel core_pattern pipe (/usr/bin/system_crash_handler) and ptrace attach.
        let _ = libc::prctl(libc::PR_SET_DUMPABLE, 0, 0, 0, 0);
        let _ = libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
        // Best-effort lock memory pages (Kindle has no swap, belt-and-suspenders).
        let _ = libc::mlockall(libc::MCL_CURRENT | libc::MCL_FUTURE);
    }
}
