;;; guix.scm - paquet Guix de gAgent, construit depuis cette copie du dépôt
;;;
;;;   guix build -f guix.scm            construire (et lancer les tests)
;;;   guix shell -D -f guix.scm         environnement de développement
;;;   guix shell -f guix.scm            essayer agentplatform, agentview...
;;;   guix package -f guix.scm          installer dans son profil
;;;
;;; Seuls les fichiers suivis par git sont pris (build/ et dist/ exclus).
;;; S-Planner (planificateur PDDL du module gagent_splanner) et H-Planner
;;; (planificateur HTN du module gagent_hplanner) sont pris sur Codeberg à
;;; un commit fixé, E-Planner (planificateur épistémique du module
;;; gagent_eplanner) à sa version publiée ; tous trois sont copiés dans
;;; les modules et ne sont nécessaires qu'à la compilation.

(use-modules (guix packages)
             (guix gexp)
             (guix git-download)
             (guix build-system cmake)
             ((guix licenses) #:prefix license:)
             (gnu packages bison)
             (gnu packages boost)
             (gnu packages check)
             (gnu packages cmake)
             (gnu packages cpp)
             (gnu packages flex)
             (gnu packages networking)
             (gnu packages pkg-config)
             (gnu packages python)
             (gnu packages textutils))

(define %source-dir (dirname (current-filename)))

(define s-planner
  (let ((commit "6215ed03087384507066601679618062aa349741")
        (revision "1"))
    (package
      (name "s-planner")
      (version (git-version "0.1.0" revision commit))
      (source (origin
                (method git-fetch)
                (uri (git-reference
                      (url "https://codeberg.org/hdd-robot/S-Planner")
                      (commit commit)))
                (file-name (git-file-name name version))
                (sha256
                 (base32
                  "187nvjwcdlp969vraf8ly6rcap32wdzfv1y63hn5xz8s9sn32kl5"))))
      (build-system cmake-build-system)
      (native-inputs
       (list bison catch2-3 flex python))
      ;; Bibliothèque statique : nlohmann/json ne sert qu'à la compiler.
      (inputs
       (list nlohmann-json))
      (home-page "https://codeberg.org/hdd-robot/S-Planner")
      (synopsis "Symbolic PDDL planner with explained plan validation")
      (description
       "S-Planner is a C++17 symbolic planner for PDDL domains, designed for
embodied agents.  It searches plans with A*, greedy best-first or
breadth-first search and the h_add, h_max and h_FF heuristics, validates
plans with an explanation of the failing step, and analyses their causal
links.  It provides the @command{s-planner} command and a C++ library.")
      (license license:gpl3+))))

(define h-planner
  (let ((commit "967d011d9e21c98c129b02afb47b3822806a6515")
        (revision "1"))
  (package
    (name "h-planner")
    (version (git-version "1.0.1" revision commit))
    (source (origin
              (method git-fetch)
              (uri (git-reference
                    (url "https://codeberg.org/hdd-robot/H-Planner")
                    (commit commit)))
              (file-name (git-file-name name version))
              (sha256
               (base32
                "1xs1d986mwxm382hzwycrabdci98hmsny820h0gxnjw8nbqf3sdg"))))
    (build-system cmake-build-system)
    (arguments
     (list
      ;; CMakeLists.txt demande CMake 3.22.
      #:cmake cmake
      #:build-type "Release"
      #:configure-flags #~(list "-DHPLANNER_BUILD_TESTS=ON")
      #:phases
      #~(modify-phases %standard-phases
          (replace 'check
            (lambda* (#:key tests? parallel-tests? #:allow-other-keys)
              (when tests?
                ;; Sans l'oracle de recherche (plusieurs minutes) ni les
                ;; instances de l'IPC, absentes du dépôt.
                (invoke "ctest" "--output-on-failure"
                        "-E" "oracle: the search|ipc\\."
                        "-j" (if parallel-tests?
                                 (number->string (parallel-job-count))
                                 "1"))))))))
    (native-inputs
     (list bison catch2-3 flex))
    (home-page "https://codeberg.org/hdd-robot/H-Planner")
    (synopsis "HTN planner for HDDL")
    (description
     "H-Planner is a hierarchical task network (HTN) planner for problems
written in HDDL, the language of the International Planning Competition.  It
grounds the problem, then searches by progression in total or partial order,
with heuristics from the task decomposition graph and from relaxed
composition; it checks the plans it finds.  It comes as a command,
@command{h-planner}, and as a C++ library with an online interface.")
    (license license:gpl3))))

(define e-planner
  (package
    (name "e-planner")
    (version "0.9.0")
    (source (origin
              (method git-fetch)
              (uri (git-reference
                    (url "https://codeberg.org/hdd-robot/E-Planner")
                    (commit (string-append "v" version))))
              (file-name (git-file-name name version))
              (sha256
               (base32
                "06wch434vddprya0hvb1nsf2kkfmfmb2sw2142pdx6vfkiz0b2bx"))))
    (build-system cmake-build-system)
    (arguments
     (list #:build-type "Release"
           #:configure-flags #~(list "-DEPLANNER_BUILD_TESTS=ON")))
    (native-inputs
     (list bison catch2-3.8 flex))
    ;; Bibliothèque statique : nlohmann/json ne sert qu'à la compiler.
    (inputs
     (list nlohmann-json))
    (home-page "https://codeberg.org/hdd-robot/E-Planner")
    (synopsis "Epistemic planner based on dynamic epistemic logic")
    (description
     "E-Planner is an epistemic planner based on dynamic epistemic logic (DEL).
It reads tasks written in EPDDL, grounds them and searches for a plan with
greedy best-first or breadth-first search.  It also validates plans and
provides a C++ library, @code{libeplanner}, for applying actions and checking
epistemic formulas from any state.")
    (license license:gpl3)))

(package
  (name "gagent")
  (version "3.8.0")
  (source (local-file %source-dir "gagent-checkout"
                      #:recursive? #t
                      #:select? (git-predicate %source-dir)))
  (build-system cmake-build-system)
  (arguments
   (list
    #:configure-flags
    #~(list "-DBUILD_EXAMPLES=OFF" "-DGAGENT_WITH_SPLANNER=ON"
            "-DGAGENT_WITH_HPLANNER=ON" "-DGAGENT_WITH_EPLANNER=ON")
    #:imported-modules `(,@%cmake-build-system-modules
                         (guix build python-build-system))
    #:modules '((guix build cmake-build-system)
                ((guix build python-build-system) #:select (python-version))
                (guix build utils))
    #:phases
    #~(modify-phases %standard-phases
        (replace 'check
          (lambda* (#:key tests? parallel-tests? #:allow-other-keys)
            (when tests?
              ;; Les tests lancent de vrais processus, sockets et files ipc
              ;; dans /tmp : un seul à la fois, pour ne pas se gêner.
              (setenv "HOME" "/tmp")
              (invoke "ctest" "--output-on-failure" "-j" "1"))))
        (add-after 'install 'tidy-layout
          ;; Le projet installe à la racine du préfixe (disposition dist/) :
          ;; on range chaque fichier à sa place habituelle.
          (lambda* (#:key inputs #:allow-other-keys)
            (let* ((site (string-append #$output "/lib/python"
                                        (python-version
                                         (assoc-ref inputs "python"))
                                        "/site-packages"))
                   (share (string-append #$output "/share/gagent"))
                   (doc (string-append #$output "/share/doc/"
                                       #$name "-" #$version)))
              (mkdir-p site)
              (rename-file (string-append #$output "/python/gagent_py")
                           (string-append site "/gagent_py"))
              (delete-file-recursively (string-append #$output "/python"))
              (mkdir-p share)
              (rename-file (string-append #$output "/src")
                           (string-append share "/template"))
              (mkdir-p doc)
              (for-each (lambda (f)
                          (rename-file (string-append #$output "/" f)
                                       (string-append doc "/" f)))
                        '("LICENSE" "README.md"))))))))
  (native-inputs
   (list bison flex pkg-config))
  ;; S-Planner, H-Planner et E-Planner sont copiés dans les modules
  ;; libgagent_splanner.so, libgagent_hplanner.so et libgagent_eplanner.so :
  ;; rien à propager. python sert aux agents Python et à bin/gagent-trace,
  ;; dont la première ligne est réécrite vers lui (phase patch-shebangs) ;
  ;; le script trouve gagent_py dans lib/pythonX.Y/site-packages.
  (inputs
   (list python s-planner h-planner e-planner))
  ;; Dépendances publiques : gAgentConfig.cmake cherche Boost, AgentCore.hpp
  ;; inclut libconfig.h++ et AclMQ.hpp zmq.h (libzmq lié en PUBLIC).
  (propagated-inputs
   (list boost libconfig nlohmann-json zeromq))
  (home-page "https://codeberg.org/hdd-robot/gAgent")
  (synopsis "C++17 library for FIPA multi-agent systems")
  (description
   "gAgent is a C++17 library for building multi-agent systems that follow
the FIPA standards: agents in their own processes, ACL messages over ZeroMQ,
AMS and DF platform services, interaction protocols, a shared environment
with subscriptions, virtual-time simulation, and Python and LLM agents.  It
comes with the @command{agentplatform} daemon and the @command{agentview}
web visualization.")
  (license license:gpl3+))
